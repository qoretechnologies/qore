# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file BaseLinkerCourierFieldsDataProvider.qc BaseLinker courier fields collection
/*  Copyright (C) 2026 Qore Technologies, s.r.o. MIT licensed. */

#! Contains all public definitions in the BaseLinkerDataProvider module
public namespace BaseLinkerDataProvider {

#! BaseLinker courier fields data provider (<tt>getCourierFields</tt>)
/** Returns the list of field definitions that <tt>createPackage</tt> accepts for a
    given courier; use this to populate courier-specific inputs.
*/
public class BaseLinkerCourierFieldsDataProvider inherits BaseLinkerDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "courier-fields",
            "desc": "List courier-specific fields accepted by `createPackage` "
                "(`getCourierFields`).",
            "type": "BaseLinkerCourierFieldsDataProvider",
            "has_record": True,
            "supports_read": True,
            "search_options": GenericRecordSearchOptions + SearchOptions,
            "constructor_options": ConstructorOptions,
        };

        const ConstructorOptions = BaseConstructorOptions;

        const SearchOptions = {
            "courier_code": <DataProviderOptionInfo>{
                "display_name": "Courier code",
                "short_desc": "BaseLinker courier code",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The courier whose field definitions should be listed.",
                "required": True,
                "ref_data": "couriers",
            },
        };
    }

    constructor(*RestClientIo::RestClientIo rest) : BaseLinkerDataProviderBase(rest) {
    }
    constructor(BaseLinkerRestClient::BaseLinkerRestConnection conn)
            : BaseLinkerDataProviderBase(conn) {
    }
    constructor(*hash<auto> options) : BaseLinkerDataProviderBase(options) {
    }

    string getName() { return "courier-fields"; }
    *string getDesc() { return ProviderInfo.desc; }

    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return (new BaseLinkerCourierFieldDefinitionDataType()).getFields();
    }

    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        if (!exists search_options.courier_code) {
            throw "BASELINKER-SEARCH-ERROR", "`courier_code` search option is required";
        }
        hash<auto> response = callMethod("getCourierFields", {
            "courier_code": search_options.courier_code,
        });
        list<auto> records = response.fields ?? ();
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond,
            search_options, (new BaseLinkerCourierFieldDefinitionDataType()).getFields());
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace BaseLinkerDataProvider
