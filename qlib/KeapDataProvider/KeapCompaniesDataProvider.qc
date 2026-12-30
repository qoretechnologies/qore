# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KeapCompaniesDataProvider.qc Keap companies collection data provider

/*  KeapCompaniesDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KeapDataProvider module
public namespace KeapDataProvider {

#! Keap companies collection data provider
public class KeapCompaniesDataProvider inherits KeapDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "companies",
            "desc": "Keap companies data provider for listing and searching companies",
            "type": "KeapCompaniesDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "supports_children": True,
            "children_can_support_apis": True,
            "constructor_options": ConstructorOptions,
            "search_options": GenericRecordSearchOptions + SearchOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "company_id": <DataProviderOptionInfo>{
                "display_name": "Company ID",
                "short_desc": "Get a specific company by ID",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter by company ID for single record lookup",
            },
            "company_name": <DataProviderOptionInfo>{
                "display_name": "Company name",
                "short_desc": "Filter by company name",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter companies by name",
            },
            "order_by": <DataProviderOptionInfo>{
                "display_name": "Order by",
                "short_desc": "Field to order results by",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Field to order results by",
            },
            "order_direction": <DataProviderOptionInfo>{
                "display_name": "Order direction",
                "short_desc": "Sort direction",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Sort direction for results",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "ASCENDING",
                        "desc": "Sort in ascending order",
                    },
                    <AllowedValueInfo>{
                        "value": "DESCENDING",
                        "desc": "Sort in descending order",
                    },
                ),
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum results",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Maximum number of results to return",
            },
        };

        #! How the list is asked for and read
        /** @since KeapDataProvider 1.7
        */
        const ListInfo = <KeapListInfo>{
            "name": "companies",
            "id_option": "company_id",
            "filters": {
                "company_name": <KeapFilterInfo>{"name": "company_name", "fields": ("company_name",)},
            },
            "orders": {
                "company_name": "name",
                "email_address": "email",
                "date_created": "create_time",
            },
            "default_order": "create_time",
            # the fields that Keap leaves out otherwise
            "fields": (
                "id", "company_name", "website", "email_address", "phone_number", "fax_number", "address", "notes",
                "custom_fields", "create_time", "update_time",
            ),
            "record_fields": (
                "website", "email_address", "phone_number", "fax_number", "address", "notes", "custom_fields",
            ),
        };

        #! Child provider map
        const ChildMap = {
            "create": Class::forName("KeapCreateCompanyDataProvider"),
            "update": Class::forName("KeapUpdateCompanyDataProvider"),
            "delete": Class::forName("KeapDeleteCompanyDataProvider"),
        };
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest) : KeapDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "companies";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Keap companies data provider for listing and searching companies";
    }

    #! Returns child provider names
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns a child provider by name
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (cls) {
            return cls.newObject(rest);
        }
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        # the fields of the record type (issue #5838: AbstractDataProvider calls this method for them)
        return (new KeapCompanyDataType()).getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        return searchList(ListInfo, ListInfo.name, where_cond, search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace KeapDataProvider
