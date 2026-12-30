# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KeapContactsDataProvider.qc Keap contacts collection data provider

/*  KeapContactsDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Keap contacts collection data provider
public class KeapContactsDataProvider inherits KeapDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "contacts",
            "desc": "Keap contacts data provider for listing and searching contacts",
            "type": "KeapContactsDataProvider",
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
            "contact_id": <DataProviderOptionInfo>{
                "display_name": "Contact ID",
                "short_desc": "Get a specific contact by ID",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter by contact ID for single record lookup",
            },
            "email": <DataProviderOptionInfo>{
                "display_name": "Email",
                "short_desc": "Filter by email address",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter contacts by email address",
            },
            "given_name": <DataProviderOptionInfo>{
                "display_name": "Given name",
                "short_desc": "Filter by first name",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter contacts by given (first) name",
            },
            "family_name": <DataProviderOptionInfo>{
                "display_name": "Family name",
                "short_desc": "Filter by last name",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter contacts by family (last) name",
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

        #! The fields of a contact that are requested
        /** Keap leaves out some of them if they are not requested

            @since KeapDataProvider 1.7
        */
        const ContactFields = (
            "id", "given_name", "family_name", "middle_name", "preferred_name", "prefix", "suffix", "email_addresses",
            "phone_numbers", "fax_numbers", "addresses", "company", "job_title", "website", "birth_date",
            "anniversary_date", "spouse_name", "time_zone", "preferred_locale", "contact_type", "source_type",
            "leadsource_id", "owner_id", "tag_ids", "custom_fields", "notes", "origin", "referral_code", "score_value",
            "social_accounts", "utm_parameters", "links", "create_time", "update_time",
        );

        #! How the list is asked for and read
        /** @since KeapDataProvider 1.7
        */
        const ListInfo = <KeapListInfo>{
            "name": "contacts",
            "id_option": "contact_id",
            "filters": {
                "email": <KeapFilterInfo>{
                    "name": "email",
                    "fields": ("email_addresses.email",),
                    "wildcard": True,
                },
                "given_name": <KeapFilterInfo>{"name": "given_name", "fields": ("given_name",), "wildcard": True},
                "family_name": <KeapFilterInfo>{"name": "family_name", "fields": ("family_name",), "wildcard": True},
            },
            "orders": {
                "date_created": "create_time",
                "last_updated": "update_time",
            },
            "default_order": "create_time",
            "fields": ContactFields,
            "record_fields": ContactFields,
        };

        #! Child provider map
        const ChildMap = {
            "create": Class::forName("KeapCreateContactDataProvider"),
            "update": Class::forName("KeapUpdateContactDataProvider"),
            "delete": Class::forName("KeapDeleteContactDataProvider"),
            "merge": Class::forName("KeapMergeContactsDataProvider"),
        };
    }

    #! Creates the object with a REST client
    constructor(KeapRestClient::KeapRestClientIo rest) : KeapDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "contacts";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Keap contacts data provider for listing and searching contacts";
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
        return (new KeapContactDataType()).getFields();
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
