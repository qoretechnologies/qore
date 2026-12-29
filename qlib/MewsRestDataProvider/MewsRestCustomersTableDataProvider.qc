# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MewsRestDataProvider module definition

/** MewsRestCustomersTableDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the MewsRestDataProvider module
public namespace MewsRestDataProvider {
#! The MewsRestCustomersTableDataProvider data provider class
public class MewsRestCustomersTableDataProvider inherits MewsRestTableDataProvider {
    public {
        #! The conditions of the search that the "get-customers" action offers
        const ConditionOptions = {
            "CustomerId": <ActionOptionInfo>{
                "display_name": "Customer ID",
                "short_desc": "The customer ID(s) to find",
                "desc": "The customer ID(s) (UUID(s)) to find",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("690c3038-0dcc-469c-8143-fff4642c99e5",),
                "preselected": True,
            },
            "ChainId": <ActionOptionInfo>{
                "display_name": "Chain ID",
                "short_desc": "Limit the search to the given chain ID(s)",
                "desc": "Limit the search to the given chain ID(s)",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("8ddea57b-6a5c-4eec-8c4c-24467dce118e",),
            },
            "Email": <ActionOptionInfo>{
                "display_name": "EMail address",
                "short_desc": "Search for customers with the given email address(es)",
                "desc": "Search for customers with the given email address(es)",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("smith@gmail.com",),
            },
            "FirstName": <ActionOptionInfo>{
                "display_name": "First name",
                "short_desc": "Search for customers with the given first name(s)",
                "desc": "Search for customers with the given first name(s)",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("John",),
            },
            "LastName": <ActionOptionInfo>{
                "display_name": "Last name",
                "short_desc": "Search for customers with the given last name(s)",
                "desc": "Search for customers with the given last name(s)",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("Smith",),
            },
            "LoyaltyCode": <ActionOptionInfo>{
                "display_name": "Loyalty code",
                "short_desc": "Search for customers with the given loyalty code(s)",
                "desc": "Search for customers with the given loyalty code(s)",
                "type": AbstractDataProviderTypeMap."list",
            },
            "ActivityState": <ActionOptionInfo>{
                "display_name": "Activity state",
                "short_desc": "Search for customers with the given activity state(s)",
                "desc": "Search for customers with the given activity state(s) (`Active` or `Deleted`)",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("Active",),
            },
        };

        #! Search options; each condition is one
        const SearchOptions = MewsRestTableDataProvider::SearchOptions + map {
            $1.key: <DataProviderOptionInfo>{
                "display_name": $1.value.display_name,
                "short_desc": $1.value.short_desc,
                "type": $1.value.type,
                "desc": $1.value.desc,
            },
        }, ConditionOptions.pairIterator();

        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "MewsRestCustomersTableDataProvider",
            "desc": "Mews customers data",
            "has_record": True,
            "supports_read": True,
            "supports_bulk_read": True,
            "supports_search_expressions": True,
            "supports_native_search": True,
            "constructor_options": ConstructorOptions,
            "search_options": SearchOptions,
            "expressions": Expressions,
        };

        #! Fields supporting >= and <= operators
        const ComparisonFields = {
            "CreatedUtc": True,
            "UpdatedUtc": True,
        };

        #! Fields supporting list equality comparisons
        const EqualityListFields = {
            "ChainId": True,
            "CustomerId": True,
            "Email": True,
            "FirstName": True,
            "LastName": True,
            "LoyaltyCode": True,
            "ActivityState": True,
        };

        #! Extent fields supported
        const Extent = {
            "Customers": True,
            "Documents": True,
            "Addresses": True,
        };

        #! Default extent
        const DefaultExtent = {
            "Customers": True,
        };

        #! Table API config
        const TableApiConfig = <MewsTableApiConfig>{
            "table": "customers",
            "path": "api/connector/v1/customers/getAll/POST",
            "body_key": "Customers",
            "comparison_fields": ComparisonFields,
            "equality_list_fields": EqualityListFields,
            "extent": Extent,
            "default_extent": DefaultExtent,
        };

        #! Constructor options
        const ConstructorOptions = MewsRestDataProvider::ConstructorOptions;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : MewsRestTableDataProvider(options, TableApiConfig) {
    }

    #! Creates the object from the arguments
    constructor(AbstractRestClient rest) : MewsRestTableDataProvider(rest, TableApiConfig){
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
}
