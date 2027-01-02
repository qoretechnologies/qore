# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SalesforceRestDataProvider module definition

/* SalesforceRestObjectDataProvider.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! Data type for Salesforce \c time fields that formats absolute Qore date values as wall-clock \c HH:mm:SS.msZ
#! (literal \c Z, no offset) and rejects relative dates instead of letting \c softstring convert them to
#! \c YYYYMMDDHHmmSS
public class SalesforceTimeDataType inherits DataProvider::QoreStringDataTypeBase {
    private {
        string field_name;
    }

    constructor(string field_name, bool nillable, *hash<auto> options)
            : QoreStringDataTypeBase(nillable ? SoftStringOrNothingType : SoftStringType, options) {
        self.field_name = field_name;
    }

    auto acceptsValue(auto value) {
        if (value.typeCode() == NT_DATE) {
            if (value.relative()) {
                throw "SALESFORCE-FIELD-ERROR", sprintf("field %y (type \"time\") cannot accept a relative date value",
                    field_name);
            }
            return value.format("HH:mm:SS.ms") + "Z";
        }
        return QoreStringDataTypeBase::acceptsValue(value);
    }
}

#! contains Salesforce object record information
hashdecl SalesforceRestRecordInfo {
    #! The record type for the object
    hash<string, AbstractDataField> record_type;

    #! The original field type names
    hash<string, string> field_types;

    #! Hash of date/time fields for this record
    hash<string, bool> date_time_fields;

    #! Hash of date fields for this record
    hash<string, bool> date_fields;

    #! Hash of time fields for this record
    hash<string, bool> time_fields;

    #! Fields that cannot be included when creating records
    hash<string, bool> no_create;

    #! Fields that cannot be included when updating records
    hash<string, bool> no_update;

    #! Fields that get a default value on create
    hash<string, bool> defaulted_on_create;
}

#! The SalesforceRestObjectDataProvider data provider class
public class SalesforceRestObjectDataProvider inherits SalesforceRestDataProviderBase {
    public {
        #! current object name
        string name;

        #! sobject description
        hash<auto> sobject;

        #! Static info for the data provider
        # a plain hash is added, so that the members that are not given keep the values of the base info; an object
        # provider has no children
        const ProviderInfo = cast<hash<DataProviderInfo>>(SalesforceRestDataProvider::ProviderInfo - "constructor_options"
                + {
            "supports_children": False,
            "children_can_support_records": False,
            "children_can_support_observers": False,
            "search_options": GenericRecordSearchOptions{"requires_result", "max_records"} + {
                "columns": <DataProviderOptionInfo>{
                    "display_name": "Columns",
                    "short_desc": "Columns to include in output",
                    "type": AbstractDataProviderTypeMap."any",
                    "desc": "column argument for the SOQL select expression",
                },
                "scope": <DataProviderOptionInfo>{
                    "display_name": "Scope",
                    "short_desc": "Query scope",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "The scope to use for the query",
                },
                "limit": <DataProviderOptionInfo>{
                    "display_name": "Limit",
                    "short_desc": "The maximum number of records to return",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "the maximum number of records to return",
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
                    "desc": "Field(s) to group results by in case there are aggregate expressions in the query; group "
                        "by argument for the SOQL select expression",
                },
                "having": <DataProviderOptionInfo>{
                    "display_name": "Having clause",
                    "short_desc": "A 'having' clause for the select expression",
                    "type": AbstractDataProviderTypeMap."hash",
                    "desc": "A `having` clause for the SOQL select expression",
                },
                "orderby": <DataProviderOptionInfo>{
                    "display_name": "Order by",
                    "short_desc": "Fields to order the query result by",
                    "type": new QoreListDataType(new Type("softlist<string>")),
                    "desc": "Sets the order by argument for the SOQL select expression",
                },
                "orderby_desc": <DataProviderOptionInfo>{
                    "display_name": "Order by descending",
                    "short_desc": "Sort in descending order",
                    "type": AbstractDataProviderTypeMap."bool",
                    "desc": "Sort in descending order",
                },
                "forview": <DataProviderOptionInfo>{
                    "display_name": "Use for view",
                    "short_desc": "Uses FOR VIEW with the query",
                    "type": AbstractDataProviderTypeMap."softbool",
                    "desc": "Uses `FOR VIEW` with the query to update the view date",
                },
                "forreference": <DataProviderOptionInfo>{
                    "display_name": "Use for reference",
                    "short_desc": "Uses FOR REFERENCE with the query",
                    "type": AbstractDataProviderTypeMap."softbool",
                    "desc": "Uses `FOR REFERENCE` with the query to update the reference date",
                },
            },
            "expressions": cast<hash<string, hash<DataProviderExpressionInfo>>>(
                map {$1.key: $1.value.exp}, SoqlExpressions.pairIterator()
            ),
            "supports_search_expressions": True,
            "upsert_options": {
                "extidfield": <DataProviderOptionInfo>{
                    "display_name": "External ID field",
                    "short_desc": "Sets the name of the external ID field",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Sets the name of the external ID field in the new record data",
                    "required": True,
                },
            },
        });
    }

    private {
        #! The description of this object type
        hash<auto> desc;

        #! Record info for this object
        hash<SalesforceRestRecordInfo> record_info();
    }

    #! Creates the object from the arguments
    constructor(RestClientIo::RestClientIo rest, string name, hash<auto> sobject) {
        if (!soql_is_object_name(name)) {
            throw "CONSTRUCTOR-ERROR", sprintf("%y is not the name of an object", name);
        }
        self.rest = rest;
        self.name = name;
        self.sobject = sobject;
        getRecordInfoIntern();
    }

    #! Returns the data provider name
    string getName() {
        return name;
    }

    #! Accepts a path of more than one key, which names a field of a related object
    bool searchAcceptsForeignPath(list<string> path) {
        return path.size() > 1 || searchAcceptsForeignField(path[0]);
    }

    #! Returns the data provider description
    *string getDesc() {
        return sprintf("Salesforce data provider for URL `%s` and sobject `%s`; supports a table-like record-based "
            "interface", rest.getSafeUrl(), name);
    }

    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return record_info.record_type;
    }

    private *hash<string, AbstractDataField> getUpdateRecordTypeImpl(*hash<auto> search_options) {
        return cast<*hash<string, AbstractDataField>>(map {
            $1.key: $1.value.getOrNothingType(),
        }, (record_info.record_type - keys record_info.no_update).pairIterator());
    }

    private *hash<string, AbstractDataField> getCreateRecordTypeImpl(*hash<auto> create_options) {
        *hash<string, QoreDataField> rv = record_info.record_type - keys record_info.no_create;
        map rv{$1}.updateFieldType(rv{$1}.getType().getOrNothingType()), keys record_info.defaulted_on_create,
            rv{$1} && rv{$1}.getType().isMandatory();
        return rv;
    }

    #! Returns a search expression for a standard search hash
    /** Conditions that are combined with @ref soql_wop_or() have a key of their own that names no field; they are
        converted here, and all others as with any other data provider.

        @param where_cond the search criteria
        @param search_options the search options

        @return a search expression corresponding to \a where_cond
    */
    *hash<auto> getSearchExpression(*hash<auto> where_cond, *hash<auto> search_options) {
        if (where_cond && !(where_cond instanceof hash<DataProviderExpression>)) {
            # once for the whole condition: the method below calls itself for the conditions of "or"
            DpqlParser::checkLevels("DATA-PROVIDER-EXPRESSION-ERROR", where_cond);
        }
        return getSearchExpressionIntern(where_cond, search_options);
    }

    #! Returns the expression for a where hash whose levels and places have been checked
    private *hash<auto> getSearchExpressionIntern(*hash<auto> where_cond, *hash<auto> search_options) {
        if (where_cond instanceof hash<DataProviderExpression>) {
            return SalesforceRestDataProviderBase::getSearchExpressionIntern(where_cond, search_options);
        }
        list<string> or_keys = map $1.key, where_cond.pairIterator(),
            AbstractDataProvider::isOperatorHash($1.value) && $1.value.op == SOQL_OP_OR;
        if (!or_keys) {
            return SalesforceRestDataProviderBase::getSearchExpressionIntern(where_cond, search_options);
        }
        list<auto> args = ();
        if (*hash<auto> other = where_cond - or_keys) {
            push args, SalesforceRestDataProviderBase::getSearchExpressionIntern(other, search_options);
        }
        map (push args, getOrExpression(where_cond{$1}.arg)), or_keys;
        return args.size() == 1 ? args[0] : <DataProviderExpression>{
            "exp": DP_OP_AND,
            "args": args,
        };
    }

    #! Returns the expression for an operator hash applied to a field in a where hash
    private hash<DataProviderExpression> getOperatorExpressionIntern(int role, hash<DataProviderInfo> info,
            string key, hash<auto> value) {
        return value.op == SOQL_OP_OR
            ? getOrExpression(value.arg)
            : SalesforceRestDataProviderBase::getOperatorExpressionIntern(role, info, key, value);
    }

    #! Returns the expression for conditions that are combined with "or"
    /** @throw WHERE-ERROR there is no condition, or one of them is empty or is not a hash; an empty condition would
        match every record
    */
    private hash<DataProviderExpression> getOrExpression(auto conds) {
        if (conds.typeCode() != NT_LIST || !conds) {
            throw "WHERE-ERROR", "\"or\" has no conditions";
        }
        list<auto> args = ();
        foreach auto cond in (conds) {
            if (cond.typeCode() != NT_HASH || !cond) {
                throw "WHERE-ERROR", sprintf("condition %d of %d of \"or\" is empty or is not a hash (type %y)",
                    $# + 1, conds.size(), cond.type());
            }
            push args, getSearchExpressionIntern(cond);
        }
        return <DataProviderExpression>{
            "exp": DP_OP_OR,
            "args": args,
        };
    }

    #! Checks that the condition of an update or a delete is not empty
    /** @throw WHERE-ERROR there is no condition, or a part of it is empty, such as "in" without a value or "and"
        without a condition; it must not stand for all records
    */
    private checkConditionNotEmpty(*hash<auto> cond) {
        if (!cond) {
            throw "WHERE-ERROR", "the records to change must be given with a condition";
        }
        if (!cond.hasKey("exp")) {
            return;
        }
        switch (cond.exp) {
            case DP_OP_AND:
            case DP_OP_OR:
            case DP_SEARCH_OP_NOT:
                if (!cond.args) {
                    throw "WHERE-ERROR", sprintf("expression %y has no conditions", cond.exp);
                }
                map checkConditionNotEmpty($1), cond.args, $1.typeCode() == NT_HASH;
                break;

            case DP_SEARCH_OP_IN:
            case SOQL_OP_NOT_IN:
            case SOQL_OP_INCLUDES:
            case SOQL_OP_EXCLUDES: {
                list<auto> values = ();
                map values += $1, cond.args, $#;
                if (!values) {
                    throw "WHERE-ERROR", sprintf("expression %y has no values", cond.exp);
                }
                break;
            }
        }
    }

    #! Rejects empty or blank string values for non-text fields in the hash condition of an update or delete
    /** The conditions of "or" and of "not" are checked as the others are

        @param where_cond the condition of the update or delete, which is not a data provider expression
        @param search_options the search options after processing by validateSearchOptions()

        @throw FIELD-VALUE-ERROR an empty or blank string is given for a field that does not take text
    */
    private checkMutationCondition(hash<auto> where_cond, *hash<auto> search_options) {
        # this checks the conditions and operators at every level
        SalesforceRestDataProviderBase::checkMutationCondition(where_cond, search_options);
        checkNegatedValues(where_cond, search_options);
    }

    #! Checks the values that "not" is applied to without another operator, also in the conditions of "or"
    private checkNegatedValues(hash<auto> where_cond, *hash<auto> search_options) {
        foreach hash<auto> i in (where_cond.pairIterator()) {
            auto value = i.value;
            while (AbstractDataProvider::isOperatorHash(value) && value.op == SOQL_OP_NOT) {
                value = value.arg;
                if (!AbstractDataProvider::isOperatorHash(value)) {
                    SalesforceRestDataProviderBase::checkMutationCondition({i.key: value}, search_options);
                }
            }
            # anything else than a list of conditions is refused by getOrExpression()
            if (AbstractDataProvider::isOperatorHash(value) && value.op == SOQL_OP_OR
                && value.arg.typeCode() == NT_LIST) {
                map checkNegatedValues($1, search_options), value.arg,
                    $1.typeCode() == NT_HASH && !($1 instanceof hash<DataProviderExpression>);
            }
        }
    }

    #! Returns a value as one segment of a URI path
    /** @param value the value, such as the ID of a record

        @return the value encoded for a URI path, so that it is always one segment

        @throw PATH-ERROR the value is empty, \c "." or \c "..", which do not name anything in a path

        @since SalesforceRestDataProvider 2.8
    */
    static string getPathSegment(string value) {
        if (value == "" || value == "." || value == "..") {
            throw "PATH-ERROR", sprintf("%y cannot be used as a name in a request path", value);
        }
        return encode_url(value, True);
    }

    #! Returns the URI path of the object or of one of its records
    /** @param segments the external ID field and value, or the ID of the record

        @throw PATH-ERROR a value cannot be used in a path
    */
    private string getObjectPath(softlist<string> segments = ()) {
        return foldl $1 + "/" + $2, ("sobjects", SalesforceRestObjectDataProvider::getPathSegment(name))
            + (map SalesforceRestObjectDataProvider::getPathSegment($1), segments);
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @see requestSearchRecordsImpl()
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        # the iterator issues "query?q=..." itself, so it needs the client rooted at the versioned
        # API base; the "rest" member targets the org host, where that path returns an HTML page
        return getRecordIterator(where_cond, search_options, False);
    }

    #! Returns an iterator for the records that match the condition
    /** @param where_cond the condition
        @param search_options the search options after processing by validateSearchOptions()
        @param for_change if @ref True, the records are updated or deleted
    */
    private AbstractDataProviderRecordIterator<hash<auto>> getRecordIterator(*hash<auto> where_cond,
            *hash<auto> search_options, bool for_change) {
        return new SalesforceRestRecordIterator(getApiRest(), name, record_info, where_cond, search_options,
            for_change);
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        hash<DataProviderInfo> rv = ProviderInfo;
        if (record_info.record_type) {
            if (sobject.queryable) {
                rv.supports_read = True;
                rv.supports_native_search = True;
                rv.has_record = True;
            }
            if (sobject.createable) {
                rv.supports_create = True;
                rv.has_record = True;
            }
            if (sobject.mergeable) {
                rv.supports_upsert = True;
                rv.has_record = True;
            }
            if (sobject.deletable) {
                rv.supports_delete = True;
                rv.has_record = True;
            }
            if (sobject.updateable) {
                rv.supports_update = True;
                rv.has_record = True;
            }
        }
        return rv;
    }

    #! Creates the given record to the data provider
    /** @param rec a hash representing a single input record
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider with the \c "id" field of the new record

        @throw DUPLICATE-RECORD Salesforce reports \c DUPLICATE_VALUE and the message identifies the existing
        record. The exception argument includes its \c id.
        @throw CREATE-ERROR the create response does not indicate success
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        # ignore fields that are not createable
        rec -= keys record_info.no_create;
        rec = fixSalesforceWriteRecord(rec);
        string url = getObjectPath();
        # the id is returned in the "id" field in the response
        hash<auto> resp;
        try {
            resp = doRestCommand("POST", url, rec);
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            hash<auto> arg = get_exception_arg_hash(ex.arg);
            hash<auto> ex_arg = arg{"request_path", "status_code", "body"};
            # check for duplicate record error
            if (arg.body[0].errorCode == "DUPLICATE_VALUE"
                && (*string id = (arg.body[0].message =~ x/record with id: ([0-9a-zA-Z]+)/)[0])) {
                ex.desc = sprintf("%s: %s", ex.err, ex.desc);
                ex.err = "DUPLICATE-RECORD";
                ex_arg.id = id;
            }
            rethrow ex.err, ex.desc, ex_arg;
        }
        if (!resp.body.success) {
            throw "CREATE-ERROR", sprintf("error creating record: %y", resp.errors);
        }
        return rec + {"id": resp.body.id};
    }

    #! Upserts the given record to the data provider
    /** @param rec a hash representing a single input record
        @param upsert_options the create options after processing by validateUpsertOptions()

        @return see @ref db_provider_upsert_results for possible values

        @throw UPSERT-ERROR the external ID field is not a field of the object, or there is no value for it
        @throw PATH-ERROR the value of the external ID field cannot be used in a request path
    */
    private string upsertRecordImpl(hash<auto> rec, *hash<auto> upsert_options) {
        string extid = upsert_options.extidfield;
        if (!record_info.record_type{extid}) {
            throw "UPSERT-ERROR", sprintf("the external ID field %y is not a field of object %y", extid, name);
        }
        # the external ID info must be removed from the request body
        *softstring extid_value = remove rec{extid};
        if (!extid_value.val()) {
            throw "UPSERT-ERROR", sprintf("Upsert request requires a value for the %y field, but none was given",
            extid);
        }
        # ignore fields that are not createable
        rec -= keys record_info.no_create;
        rec = fixSalesforceWriteRecord(rec);
        string url = getObjectPath((extid, extid_value));
        # the id is returned in the "id" field in the response
        hash<auto> resp;
        try {
            resp = doRestCommand("PATCH", url, rec);
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            throw ex.err, ex.desc, get_exception_arg_hash(ex.arg){"request_path", "status_code", "body"};
        }
        if (!resp.body.success) {
            throw "UPSERT-ERROR", sprintf("error upserting record with external ID %y = %y: %y", extid, extid_value,
                resp.errors);
        }
        # status code 201 = inserted, 204 = updated
        return resp.status_code == 201
            ? UpsertResultInserted
            : UpsertResultUpdated;
    }

    #! Updates zero or more records matching the search options
    /** @param set the hash of field data to set
        @param where_cond a hash for identifying the record(s) to be updated
        @param search_options the update options after processing by validateSearchOptions()

        @return the number of records updated
    */
    private int updateRecordsImpl(hash<auto> set, *hash<auto> where_cond, *hash<auto> search_options) {
        checkConditionNotEmpty(where_cond);
        # ignore fields that are not updateable
        set -= keys record_info.no_update;
        set = fixSalesforceWriteRecord(set);
        list<string> ids = getRecordIds(where_cond, search_options);
        map updateSingleRecord($1, set), ids;
        return ids.size();
    }

    #! Deletes zero or more records
    /**
        @param where_cond a hash for identifying the record(s) to be deleted
        @param search_options the delete options after processing by validateSearchOptions()

        @return the number of records deleted
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        checkConditionNotEmpty(where_cond);
        list<string> ids = getRecordIds(where_cond, search_options);
        map deleteSingleRecord($1), ids;
        return ids.size();
    }

    #! Returns the IDs of the records to update or delete
    /** All IDs are read and checked before the first record is changed.

        @throw WHERE-ERROR the condition has a value that is refused, or a record has no ID
        @throw PATH-ERROR the ID of a record cannot be used in the path of a request
        @throw SELECT-ERROR an option cannot be used here, or not all matching records can be read
        @throw MAX-RECORDS-EXCEEDED there are more records than \c max_records
    */
    private list<string> getRecordIds(*hash<auto> where_cond, *hash<auto> search_options) {
        if (search_options.groupby || search_options.having) {
            throw "SELECT-ERROR", "options \"groupby\" and \"having\" cannot be used to update or delete records";
        }
        AbstractDataProviderRecordIterator i = getRecordIterator(where_cond, search_options + {"columns": ("Id",)},
            True);
        list<string> ids = ();
        while (i.next()) {
            auto id = i.getValue().Id;
            if (id.typeCode() != NT_STRING) {
                throw "WHERE-ERROR", sprintf("the response for %y has a record without an ID; no record was changed",
                    name);
            }
            # raises an error if the ID cannot be used in the path of a request
            SalesforceRestObjectDataProvider::getPathSegment(id);
            push ids, id;
        }
        return ids;
    }

    #! updates a single record
    private updateSingleRecord(string id, hash<auto> set) {
        string url = getObjectPath(id);
        try {
            doRestCommand("PATCH", url, set);
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            throw ex.err, ex.desc, get_exception_arg_hash(ex.arg){"request_path", "status_code", "body"};
        }
    }

    #! deletes a single record
    private deleteSingleRecord(string id) {
        string url = getObjectPath(id);
        try {
            doRestCommand("DELETE", url);
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            throw ex.err, ex.desc, get_exception_arg_hash(ex.arg){"request_path", "status_code", "body"};
        }
    }

    #! Retrieves the record type
    private getRecordInfoIntern() {
        desc = doRestCommand("GET", getObjectPath("describe")).body;
        foreach hash<auto> field in (desc.fields) {
            hash<auto> info += {
                "name": field.name,
                "display_name": field.label,
                "short_desc": field.label,
            };
            if (field.hasKey("createable") && !field.createable) {
                info.attr.createable = False;
                record_info.no_create{field.name} = True;
            }
            if (field.hasKey("updateable") && !field.updateable) {
                info.attr.updateable = False;
                record_info.no_update{field.name} = True;
            }
            if (field.defaultedOnCreate) {
                record_info.defaulted_on_create{field.name} = True;
            }
            hash<auto> opts += {
                "qore.no_null": True,
            };
            record_info.field_types{field.name} = field.type;
            switch (field.type) {
                case "string":
                case "id":
                case "textarea":
                case "email":
                case "reference":
                case "phone":
                case "url": {
                    if (field.length) {
                        opts."string.max_size_chars" = field.length;
                    }
                    info.type = AbstractDataProviderType::get(
                        field.nillable ? SoftStringOrNothingType : SoftStringType, opts
                    );
                    break;
                }

                case "picklist":
                    string typename = field.picklistValues[0].value.type();
                    if (field.nillable) {
                        typename = "*" + typename;
                    }
                    info.type = AbstractDataProviderType::get(typename, opts);
                    info.allowed_values = ();
                    foreach hash<auto> h in (field.picklistValues) {
                        if (!h.active) {
                            continue;
                        }
                        if (h.defaultValue) {
                            info.default_value = h.value;
                        }
                        info.allowed_values += <AllowedValueInfo>{
                            "display_name": h.label,
                            "value": h.value,
                        };
                    }
                    break;

                case "datetime":
                    info.type = AbstractDataProviderType::get(field.nillable ? SoftDateOrNothingType : SoftDateType,
                        opts);
                    record_info.date_time_fields{field.name} = True;
                    break;

                case "date":
                    info.type = AbstractDataProviderType::get(field.nillable ? SoftDateOrNothingType : SoftDateType,
                        opts);
                    record_info.date_fields{field.name} = True;
                    break;

                case "time":
                    info.type = new SalesforceTimeDataType(field.name, boolean(field.nillable),
                        field.nillable ? (opts - "qore.no_null") : opts);
                    record_info.time_fields{field.name} = True;
                    break;

                case "int":
                    info.type = AbstractDataProviderType::get(field.nillable ? SoftIntOrNothingType : SoftIntType,
                        opts);
                    break;

                case "percent":
                case "currency":
                case "double":
                    info.type = new SalesforceNumberDataType(field.nillable ? SoftFloatOrNothingType : SoftFloatType,
                        opts);
                    break;

                case "boolean":
                    info.type = AbstractDataProviderType::get(field.nillable ? SoftBoolOrNothingType : SoftBoolType,
                        opts);
                    break;

                case "address":
                    info.type = new HashDataType(field.nillable ? AutoHashOrNothingType : AutoHashType, field.type,
                        opts);
                    break;

                default:
                    info.type = AbstractDataProviderType::get(AbstractDataProviderType::anyType, opts);
                    break;
            }
            record_info.record_type{field.name} = new QoreDataField(info);
        }
    }

    #! Fix salesforce records for write serialization (create, upsert, and update)
    /** Ensure that:
        - \c date fields are serialized as \c YYYY-MM-DD strings
        - \c datetime fields are serialized as ISO 8601 \c YYYY-MM-DDTHH:mm:SS.msZ strings with offset
        - \c time fields are serialized as \c HH:mm:SS.msZ strings with a literal \c Z (wall-clock time, no offset)
        - text fields (\c string, \c id, \c textarea, \c email, \c reference, \c phone, \c url) apply the soft string
          conversion advertised by their field type
        - relative dates for \c date, \c datetime, or \c time fields, and date values for other non-date fields, raise
          \c SALESFORCE-FIELD-ERROR naming the field
    */
    private *hash<auto> fixSalesforceWriteRecord(*hash<auto> rec) {
        if (!rec) {
            return rec;
        }
        hash<auto> rv = {};
        foreach hash<auto> i in (rec.pairIterator()) {
            if (i.value.typeCode() == NT_DATE) {
                *string sf_type = record_info.field_types{i.key};
                switch (sf_type) {
                    case "date":
                        if (i.value.relative()) {
                            throw "SALESFORCE-FIELD-ERROR", sprintf("field %y (type %y) cannot accept a relative date "
                                "value", i.key, sf_type);
                        }
                        rv{i.key} = i.value.format("YYYY-MM-DD");
                        break;
                    case "datetime":
                        if (i.value.relative()) {
                            throw "SALESFORCE-FIELD-ERROR", sprintf("field %y (type %y) cannot accept a relative date "
                                "value", i.key, sf_type);
                        }
                        rv{i.key} = i.value.format("YYYY-MM-DDTHH:mm:SS.msZ");
                        break;
                    case "time":
                        if (i.value.relative()) {
                            throw "SALESFORCE-FIELD-ERROR", sprintf("field %y (type %y) cannot accept a relative date "
                                "value", i.key, sf_type);
                        }
                        rv{i.key} = i.value.format("HH:mm:SS.ms") + "Z";
                        break;
                    case "string":
                    case "id":
                    case "textarea":
                    case "email":
                    case "reference":
                    case "phone":
                    case "url":
                        rv{i.key} = record_info.record_type{i.key}.acceptsValue(i.value);
                        break;
                    default:
                        if (i.value.relative()) {
                            throw "SALESFORCE-FIELD-ERROR", sprintf("field %y (type %y) cannot accept a relative date "
                                "value", i.key, sf_type ?? "unknown");
                        }
                        throw "SALESFORCE-FIELD-ERROR", sprintf("field %y (type %y) cannot accept a date value",
                            i.key, sf_type ?? "unknown");
                }
            } else {
                rv{i.key} = i.value;
            }
        }
        return rv;
    }
}
}
