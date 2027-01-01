# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ODataEntityDataProvider class definition

/* ODataEntityDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the CdsRestDataProvider module
public namespace CdsRestDataProvider {
#! Unified OData entity data provider class
/** Provides full CRUD operations for both Dynamics 365 CDS and Business Central entities.
    Behavior is driven by the API profile and optional company context.
*/
public class ODataEntityDataProvider inherits AbstractODataEntityDataProvider {
    public {
        #! Company ID (only set for Business Central)
        *string companyId;

        #! Metadata description from $metadata (only for CDS)
        *hash<auto> meta;

        #! Static provider info for BC (no groupby support)
        const BcProviderInfo = <DataProviderInfo>{
            "type": "ODataEntityDataProvider",
            "supports_children": False,
            "has_record": True,
            "supports_read": True,
            "supports_native_search": True,
            "supports_update": True,
            "supports_upsert": True,
            "supports_delete": True,
            "supports_create": True,
            "search_options": ODataSearchOptions,
        };

        #! Static provider info for CDS (with groupby support)
        # a plain hash is added, so that the members that are not given keep the values of the base info; an entity
        # provider has no children
        const CdsProviderInfo = cast<hash<DataProviderInfo>>(CdsRestDataProvider::ProviderInfo - "constructor_options"
                + {
            "supports_children": False,
            "children_can_support_records": False,
            "children_can_support_observers": False,
            "search_options": ODataSearchOptions + {
                "groupby": <DataProviderOptionInfo>{
                    "display_name": "Group by",
                    "short_desc": "Field(s) to group results by",
                    "type": new QoreListDataType(new Type("softlist<auto>")),
                    "desc": "Field(s) to group results by in case there are aggregate expressions in the query; "
                        "`groupby` argument for the query expression",
                },
            },
        });
    }

    #! Creates the object for Dynamics 365 CDS (no company context)
    /** @param rest the REST client connection
        @param name the entity name
        @param meta metadata from $metadata endpoint
    */
    constructor(CdsRestClient::CdsRestClientIo rest, string name, hash<auto> meta)
            : AbstractODataEntityDataProvider(rest, name) {
        self.meta = meta;
    }

    #! Creates the object for Business Central (with company context)
    /** @param rest the REST client connection
        @param companyId the company ID
        @param name the entity name
    */
    constructor(CdsRestClient::CdsRestClientIo rest, string companyId, string name)
            : AbstractODataEntityDataProvider(rest, name) {
        # Company IDs are unquoted OData keys, including in the sample and iterator requests.
        if (companyId !~ /^[A-Za-z0-9_-]+$/) {
            throw "BC-COMPANY-ERROR", "Expected a nonempty Business Central company identifier";
        }
        self.companyId = companyId;
    }

    #! Returns the URI for an entity
    /** @return the request path for the entity, with characters not valid in a request target percent-encoded
    */
    private string getEntityUri(*string id) {
        string uri = companyId
            # Business Central: company-scoped URI
            ? sprintf("companies(%s)/%s", companyId, name)
            # Dynamics CDS: direct entity URI
            : record_info.entity_name;
        uri = CdsRestDataProviderBase::encodeRequestPath(uri);
        if (exists id) {
            # the key is an OData literal of the key's type (a GUID is written without quotes), and is encoded as a
            # part of the path segment, so that no character of it ends the segment
            uri += "(" + CdsRestDataProviderBase::encodePathSegment(
                AbstractODataRecordIterator::getODataLiteral(id, record_info.field_types{record_info.key})) + ")";
        }
        return uri;
    }

    #! Creates a record iterator
    private AbstractDataProviderRecordIterator<hash<auto>> createRecordIterator(*hash<auto> where_cond, *hash<auto> search_options) {
        string entity_path = companyId
            ? sprintf("companies(%s)/%s", companyId, name)
            : record_info.entity_name;
        return new ODataRecordIterator(rest, entity_path, record_info, where_cond, search_options);
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        hash<DataProviderInfo> rv;
        if (companyId) {
            # Business Central
            rv = BcProviderInfo;
        } else {
            # Dynamics CDS
            rv = CdsProviderInfo;
            if (meta.Key.PropertyRef."^attributes^".Name) {
                rv += {
                    "has_record": True,
                    "supports_read": True,
                    "supports_native_search": True,
                    "supports_update": True,
                    "supports_upsert": True,
                    "supports_delete": True,
                    "supports_create": True,
                };
            }
        }
        # Add expression support for both platforms
        rv += {
            "supports_search_expressions": True,
            "expressions": (map {$1.key: $1.value.exp}, ODataExpressions.pairIterator()),
        };
        return rv;
    }

    #! Check if error is a duplicate record error
    private bool isDuplicateError(hash<ExceptionInfo> ex) {
        if (companyId) {
            # Business Central
            return ex.err == "BadRequest" || ex.err =~ /duplicate/i;
        }
        # Dynamics CDS
        # ex.arg is of any type (a hashdecl without decoded_body, an object, NOTHING): only a hash has the key (qore#9047)
        return ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("decoded_body")
            && ex.arg.decoded_body.error."code" == "0x80040237";
    }

    #! Process create response to extract new record ID (CDS only)
    private *hash<auto> processCreateResponse(hash<auto> rec, hash<RestClient::RestResponseInfo> resp) {
        if (companyId) {
            # Business Central - ID is in response body
            return resp.body;
        }
        # Dynamics CDS - extract ID from OData-EntityId header; response header names are in lower case
        *string entity_id = RestClient::RestClient::getSingleHeaderValue(resp.headers."odata-entityid");
        *string new_key = (entity_id =~ x/\(([-0-9a-f]+)\)$/)[0];
        if (!new_key) {
            throw "CDS_ENTITY-CREATE-ERROR", sprintf("failed to find new entity ID in OData-EntityId header: %y",
                entity_id);
        }
        return rec + {record_info.key: new_key};
    }

    #! Get headers for upsert operation
    private hash<auto> getUpsertHeaders(string id) {
        if (companyId) {
            # Business Central - needs ETag
            *string etag = getRecordEtag(id);
            if (etag) {
                return {"If-Match": etag};
            }
        }
        return {};
    }

    #! Get headers for update operation
    private hash<auto> getUpdateHeaders(string id) {
        # Without this condition, Dataverse can insert a missing record on PATCH.
        if (!companyId) {
            return {"If-Match": "*"};
        }
        *string etag = getRecordEtag(id);
        if (!etag) {
            throw "BC-ETAG-ERROR", "Cannot change a Business Central record without its ETag";
        }
        return {"If-Match": etag};
    }

    private hash<auto> getDeleteHeaders(string id) {
        return companyId ? getUpdateHeaders(id) : {};
    }

    #! Check if upsert resulted in insert or update
    private string checkUpsertResult(hash<RestClient::RestResponseInfo> resp, date now) {
        if (companyId) {
            # Business Central - check systemCreatedAt field
            if (resp.body.systemCreatedAt) {
                date created = date(resp.body.systemCreatedAt);
                if (created < now) {
                    return UpsertResultUpdated;
                }
            }
            # Record was just created (systemCreatedAt >= now or not set)
            return UpsertResultInserted;
        }
        # Dynamics CDS - check createdon field
        if ((*string createdon = resp.body.createdon) && date(createdon) < now) {
            return UpsertResultUpdated;
        }
        return UpsertResultInserted;
    }

    #! Gets the ETag for a record (BC only)
    private *string getRecordEtag(string id) {
        string url = getEntityUri(id);
        try {
            hash<RestClient::RestResponseInfo> resp = rest.restGet(url);
            return resp.body."@odata.etag";
        } catch (hash<ExceptionInfo> ex) {
            # If record doesn't exist, return nothing; the exception argument of an error response includes the
            # response
            if (ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("status_code") && ex.arg.status_code == 404) {
                return NOTHING;
            }
            rethrow;
        }
    }

    #! Initializes record info
    private initRecordInfo() {
        if (companyId) {
            initRecordInfoFromSample();
        } else {
            initRecordInfoFromMetadata();
        }
    }

    #! Initializes record info from CDS $metadata
    private initRecordInfoFromMetadata() {
        *string key = meta.Key.PropertyRef."^attributes^".Name;
        if (!key) {
            throw "CDS-ENTITY-ERROR", sprintf("entity %y has no key property (%y)", name, meta.Key);
        }
        record_info.key = key;
        # get entity set name
        setEntitySetName();
        foreach hash<auto> field in (meta.Property) {
            AbstractDataProviderType type;
            hash<auto> opts += {
                "qore.no_null": True,
            };
            hash<auto> attr = field."^attributes^";
            string cdstype;
            switch (attr.Type) {
                case "Edm.String":
                    type = AbstractDataProviderType::get(SoftStringOrNothingType, opts);
                    break;

                case "Edm.Guid":
                    type = AbstractDataProviderType::get(SoftStringOrNothingType, opts);
                    cdstype = "guid";
                    break;

                case "Edm.Int32":
                case "Edm.Int64":
                    type = AbstractDataProviderType::get(SoftIntOrNothingType, opts);
                    break;

                case "Edm.Double":
                case "Edm.Decimal":
                    type = AbstractDataProviderType::get(SoftFloatOrNothingType, opts);
                    break;

                case "Edm.Boolean":
                    type = AbstractDataProviderType::get(SoftBoolOrNothingType, opts);
                    break;

                case "Edm.Binary":
                    type = AbstractDataProviderType::get(SoftBinaryOrNothingType, opts);
                    break;

                case "Edm.DateTimeOffset":
                    record_info.date_time_fields{attr.Name} = True;
                    type = AbstractDataProviderType::get(SoftDateOrNothingType, opts);
                    break;

                default:
                    type = AbstractDataProviderType::get(AbstractDataProviderType::anyType, opts);
                    break;
            }
            # get description
            *string desc;
            foreach hash<auto> i in (field.Annotation) {
                if (i."^attributes^".Term == "Org.OData.Core.V1.Description") {
                    desc = i."^attributes^".String;
                    break;
                }
            }
            record_info.field_types{attr.Name} = cdstype ?? type.getBaseTypeName();
            record_info.record_type{attr.Name} = new QoreDataField(attr.Name, desc, type);
        }
    }

    #! Determine the entity set name for the entity (CDS only)
    private setEntitySetName() {
        try {
            string uri = "EntityDefinitions(LogicalName=" + CdsRestDataProviderBase::encodePathSegment(
                AbstractODataRecordIterator::getODataStringLiteral(name)) + ")?$select=EntitySetName";
            hash<RestClient::RestResponseInfo> resp = rest.restGet(uri);
            *string entity_set_name;
            if (!(entity_set_name = resp.body.EntitySetName)) {
                throw "CDS-ENTITY-SET-ERROR", sprintf("missing entity set name for %y in %y (query %y)", name, resp.body,
                    uri);
            }
            record_info.entity_name = entity_set_name;
            return;
        } catch (hash<ExceptionInfo> ex) {
            # the exception argument of an error response includes the response
            if (ex.arg.typeCode() != NT_HASH || !ex.arg.hasKey("status_code") || ex.arg.status_code != 403) {
                rethrow;
            }
        }
        # if we get a 403 Unauthorized response, then we determine the entity set name with a heuristic
        record_info.entity_name = name;
        if (name[-1] == "y") {
            splice record_info.entity_name, -1, 1, "ies";
        } else {
            record_info.entity_name += "s";
        }
    }

    #! Initializes record info by inferring schema from sample record (BC)
    private initRecordInfoFromSample() {
        # Business Central uses "id" as the primary key for most entities
        record_info.key = "id";
        record_info.entity_name = name;

        # Try to get schema from a sample record
        try {
            # Try to get a single record to infer schema
            string uri = CdsRestDataProviderBase::encodeRequestPath(sprintf("companies(%s)/%s?$top=1", companyId,
                name));
            hash<RestClient::RestResponseInfo> resp = rest.restGet(uri);
            if (resp.body.value && resp.body.value.size() > 0) {
                inferRecordTypeFromSample(resp.body.value[0]);
                return;
            }
        } catch (hash<ExceptionInfo> ex) {
            # If we can't get schema, use a basic type
        }

        # Fallback: use generic auto type
        record_info.record_type = {
            "id": new QoreDataField("id", "Record ID", AbstractDataProviderType::get(SoftStringOrNothingType)),
        };
        record_info.field_types.id = "guid";
    }

    #! Infers record type from a sample record
    private inferRecordTypeFromSample(hash<auto> sample) {
        foreach hash<auto> i in (sample.pairIterator()) {
            # Skip OData metadata fields
            if (i.key =~ /^@/) {
                continue;
            }

            AbstractDataProviderType type;
            hash<auto> opts = {"qore.no_null": True};
            string fieldType;

            switch (i.value.typeCode()) {
                case NT_STRING:
                    # Check if it looks like a GUID
                    if (i.value =~ /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i) {
                        type = AbstractDataProviderType::get(SoftStringOrNothingType, opts);
                        fieldType = "guid";
                    } else if (i.value =~ /^\d{4}-\d{2}-\d{2}T/) {
                        # ISO date/time format
                        type = AbstractDataProviderType::get(SoftDateOrNothingType, opts);
                        fieldType = "datetime";
                        record_info.date_time_fields{i.key} = True;
                    } else {
                        type = AbstractDataProviderType::get(SoftStringOrNothingType, opts);
                        fieldType = "string";
                    }
                    break;

                case NT_INT:
                    type = AbstractDataProviderType::get(SoftIntOrNothingType, opts);
                    fieldType = "int";
                    break;

                case NT_FLOAT:
                    type = AbstractDataProviderType::get(SoftFloatOrNothingType, opts);
                    fieldType = "double";
                    break;

                case NT_NUMBER:
                    type = AbstractDataProviderType::get(SoftFloatOrNothingType, opts);
                    fieldType = "decimal";
                    break;

                case NT_BOOLEAN:
                    type = AbstractDataProviderType::get(SoftBoolOrNothingType, opts);
                    fieldType = "bool";
                    break;

                case NT_DATE:
                    type = AbstractDataProviderType::get(SoftDateOrNothingType, opts);
                    fieldType = "datetime";
                    record_info.date_time_fields{i.key} = True;
                    break;

                case NT_NULL:
                case NT_NOTHING:
                    type = AbstractDataProviderType::get(AbstractDataProviderType::anyType, opts);
                    fieldType = "auto";
                    break;

                default:
                    type = AbstractDataProviderType::get(AbstractDataProviderType::anyType, opts);
                    fieldType = "auto";
                    break;
            }

            record_info.field_types{i.key} = fieldType;
            record_info.record_type{i.key} = new QoreDataField(i.key, NOTHING, type);
        }
    }
}
}
