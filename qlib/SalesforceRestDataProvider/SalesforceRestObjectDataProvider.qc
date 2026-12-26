# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SalesforceRestDataProvider module definition

/** SalesforceRestObjectDataProvider.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
        self.rest = rest;
        self.name = name;
        self.sobject = sobject;
        getRecordInfoIntern();
    }

    #! Returns the data provider name
    string getName() {
        return name;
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

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @see requestSearchRecordsImpl()
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        where_cond = fixSalesforceRecord(where_cond);
        # the iterator issues "query?q=..." itself, so it needs the client rooted at the versioned
        # API base; the "rest" member targets the org host, where that path returns an HTML page
        return new SalesforceRestRecordIterator(getApiRest(), name, record_info, where_cond,
            search_options);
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

        @throw DUPLICATE-RECORD this exception should be thrown if the provider fails due to an attempt to create a
        duplicate record
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        # ignore fields that are not createable
        rec -= keys record_info.no_create;
        rec = fixSalesforceWriteRecord(rec);
        string url = sprintf("sobjects/%s", name);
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
    */
    private string upsertRecordImpl(hash<auto> rec, *hash<auto> upsert_options) {
        string extid = upsert_options.extidfield;
        # the external ID info must be removed from the request body
        *softstring extid_value = remove rec{extid};
        if (!extid_value.val()) {
            throw "UPSERT-ERROR", sprintf("Upsert request requires a value for the %y field, but none was given",
            extid);
        }
        # ignore fields that are not createable
        rec -= keys record_info.no_create;
        rec = fixSalesforceWriteRecord(rec);
        string url = sprintf("sobjects/%s/%s/%s", name, extid, extid_value);
        # the id is returned in the "id" field in the response
        hash<auto> resp;
        try {
            resp = doRestCommand("PATCH", url, rec);
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            throw ex.err, ex.desc, get_exception_arg_hash(ex.arg){"request_path", "status_code", "body"};
        }
        if (!resp.body.success) {
            throw "UPSERT-ERROR", sprintf("error upserting record with external ID %y = %y: %y", extid, rec{extid},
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
    private int updateRecordsImpl(hash<auto> set, hash<auto> where_cond, *hash<auto> search_options) {
        # ignore fields that are not updateable
        set -= keys record_info.no_update;
        set = fixSalesforceWriteRecord(set);
        # Check if where_cond is a simple hash with Id (not an expression)
        if (!where_cond.exp && where_cond.Id) {
            updateSingleRecord(where_cond.Id, set);
            return 1;
        }
        if (!where_cond.exp) {
            where_cond = fixSalesforceRecord(where_cond);
        }
        AbstractDataProviderRecordIterator i = searchRecordsImpl(where_cond, search_options);
        int count = 0;
        map (updateSingleRecord(i.getValue().Id, set), ++count), i;
        return count;
    }

    #! Deletes zero or more records
    /**
        @param where_cond a hash for identifying the record(s) to be deleted
        @param search_options the delete options after processing by validateSearchOptions()

        @return the number of records deleted
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        # Check if where_cond is a simple hash with Id (not an expression)
        if (!where_cond.exp && where_cond.Id) {
            deleteSingleRecord(where_cond.Id);
            return 1;
        }
        if (!where_cond.exp) {
            where_cond = fixSalesforceRecord(where_cond);
        }
        AbstractDataProviderRecordIterator i = searchRecordsImpl(where_cond, search_options);
        int count = 0;
        map (deleteSingleRecord(i.getValue().Id), ++count), i;
        return count;
    }

    #! updates a single record
    private updateSingleRecord(string id, hash<auto> set) {
        string url = sprintf("sobjects/%s/%s", name, id);
        try {
            doRestCommand("PATCH", url, set);
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            throw ex.err, ex.desc, get_exception_arg_hash(ex.arg){"request_path", "status_code", "body"};
        }
    }

    #! deletes a single record
    private deleteSingleRecord(string id) {
        string url = sprintf("sobjects/%s/%s", name, id);
        try {
            doRestCommand("DELETE", url);
        } catch (hash<ExceptionInfo> ex) {
            # ensure that any error response body is included in the exception
            throw ex.err, ex.desc, get_exception_arg_hash(ex.arg){"request_path", "status_code", "body"};
        }
    }

    #! Retrieves the record type
    private getRecordInfoIntern() {
        desc = doRestCommand("GET", "sobjects/" + name + "/describe").body;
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
                    info.type = AbstractDataProviderType::get(field.nillable ? SoftFloatOrNothingType : SoftFloatType,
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

    #! Fix salesforce records for serialization in conditions
    /** Ensure that:
        - \c DATE fields are serialized as YYYY-MM-DD strings
        - \c TIME fields are serialized as HH:mm:SS.xx strings
    */
    private *hash<auto> fixSalesforceRecord(*hash<auto> rec) {
        hash<auto> rv;
        foreach hash<auto> i in (rec.pairIterator()) {
            if (i.value.typeCode() == NT_DATE) {
                if (record_info.field_types{i.key} == "date") {
                    rv{i.key} = i.value.format("YYYY-MM-DD");
                } else if (record_info.field_types{i.key} == "time") {
                    rv{i.key} = i.value.format("HH:mm:SS.xxZ");
                }
            } else {
                rv{i.key} = i.value;
            }
        }
        return rv;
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
