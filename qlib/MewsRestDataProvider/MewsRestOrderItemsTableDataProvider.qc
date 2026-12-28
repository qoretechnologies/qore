# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MewsRestDataProvider module definition

/** MewsRestOrderItemsTableDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! The MewsRestOrderItemsTableDataProvider data provider class
public class MewsRestOrderItemsTableDataProvider inherits MewsRestTableDataProvider {
    public {
        #! The conditions of the search that the "get-order-items" action offers
        const ConditionOptions = {
            "ClosedUtcStart": <ActionOptionInfo>{
                "display_name": "Closed date start",
                "short_desc": "The earliest date and time of the closed date",
                "desc": "The earliest date and time of the closed date; i.e. `ClosedUtc` >= <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-01-01T00:00:00Z,
                "preselected": True,
            },
            "ClosedUtcEnd": <ActionOptionInfo>{
                "display_name": "Closed date end",
                "short_desc": "The upper limit of the closed date (and time) range",
                "desc": "The upper limit of the closed date (and time) range; i.e. `ClosedUtc` < <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-02-01T00:00:00Z,
                "preselected": True,
            },
            "CreatedUtcStart": <ActionOptionInfo>{
                "display_name": "Created date start",
                "short_desc": "The earliest date and time of the created date",
                "desc": "The earliest date and time of the created date; i.e. `CreatedUtc` >= <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-01-01T00:00:00Z,
            },
            "CreatedUtcEnd": <ActionOptionInfo>{
                "display_name": "Created date end",
                "short_desc": "The upper limit of the created date (and time) range",
                "desc": "The upper limit of the created date (and time) range; i.e. `CreatedUtc` < <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-02-01T00:00:00Z,
            },
            "UpdatedUtcStart": <ActionOptionInfo>{
                "display_name": "Updated date start",
                "short_desc": "The earliest date and time of the updated date",
                "desc": "The earliest date and time of the updated date; i.e. `UpdatedUtc` >= <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-01-01T00:00:00Z,
            },
            "UpdatedUtcEnd": <ActionOptionInfo>{
                "display_name": "Updated date end",
                "short_desc": "The upper limit of the updated date (and time) range",
                "desc": "The upper limit of the updated date (and time) range; i.e. `UpdatedUtc` < <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-02-01T00:00:00Z,
            },
            "ChargedUtcStart": <ActionOptionInfo>{
                "display_name": "Charged date start",
                "short_desc": "The earliest date and time of the charged date",
                "desc": "The earliest date and time of the charged date; i.e. `ChargedUtc` >= <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-01-01T00:00:00Z,
            },
            "ChargedUtcEnd": <ActionOptionInfo>{
                "display_name": "Charged date end",
                "short_desc": "The upper limit of the charged date (and time) range",
                "desc": "The upper limit of the charged date (and time) range; i.e. `ChargedUtc` < <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-02-01T00:00:00Z,
            },
            "ConsumedUtcStart": <ActionOptionInfo>{
                "display_name": "Consumed date start",
                "short_desc": "The earliest date and time of the consumed date",
                "desc": "The earliest date and time of the consumed date; i.e. `ConsumedUtc` >= <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-01-01T00:00:00Z,
            },
            "ConsumedUtcEnd": <ActionOptionInfo>{
                "display_name": "Consumed date end",
                "short_desc": "The upper limit of the consumed date (and time) range",
                "desc": "The upper limit of the consumed date (and time) range; i.e. `ConsumedUtc` < <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-02-01T00:00:00Z,
            },
            "CanceledUtcStart": <ActionOptionInfo>{
                "display_name": "Canceled date start",
                "short_desc": "The earliest date and time of the canceled date",
                "desc": "The earliest date and time of the canceled date; i.e. `CanceledUtc` >= <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-01-01T00:00:00Z,
            },
            "CanceledUtcEnd": <ActionOptionInfo>{
                "display_name": "Canceled date end",
                "short_desc": "The upper limit of the canceled date (and time) range",
                "desc": "The upper limit of the canceled date (and time) range; i.e. `CanceledUtc` < <this date>",
                "type": AbstractDataProviderTypeMap."date",
                "example_value": 2024-02-01T00:00:00Z,
            },
            "EnterpriseId": <ActionOptionInfo>{
                "display_name": "Enterprise ID",
                "short_desc": "The enterprise ID(s) for the search",
                "desc": "The enterprise ID(s) for the search",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("851df8c8-90f2-4c4a-8e01-a4fc46b25178",),
            },
            "OrderItemId": <ActionOptionInfo>{
                "display_name": "Order item ID",
                "short_desc": "The order item ID(s) for the search",
                "desc": "The order item ID(s) for the search",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("62f15146-9597-4169-9d05-b0b5011f0b1d",),
            },
            "ServiceOrderId": <ActionOptionInfo>{
                "display_name": "Service order ID",
                "short_desc": "The service order ID(s) for the search",
                "desc": "The service order ID(s) for the search",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("44fa5fa0-2f98-46d8-9bd8-b0b5011f0a5f",),
            },
            "ServiceId": <ActionOptionInfo>{
                "display_name": "Service ID",
                "short_desc": "The service ID(s) for the search",
                "desc": "The service ID(s) for the search",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("f38cac87-196b-4a5a-9c45-b046006ba01b",),
            },
            "BillId": <ActionOptionInfo>{
                "display_name": "Bill ID",
                "short_desc": "The bill ID(s) for the search",
                "desc": "The bill ID(s) for the search",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("dfd04d00-02b1-4843-ab7e-b0b5012055c1",),
            },
            "AccountingState": <ActionOptionInfo>{
                "display_name": "Accounting state",
                "short_desc": "The accounting state(s) for the search",
                "desc": "The accounting state(s) for the search; `Open`, `Closed`, `Inactive`, or `Canceled`",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("Closed",),
            },
            "Type": <ActionOptionInfo>{
                "display_name": "Order item type",
                "short_desc": "The order item type(s) for the search",
                "desc": "The order item type(s) for the search",
                "type": AbstractDataProviderTypeMap."list",
                "example_value": ("Deposit",),
            },
            "Currency": <ActionOptionInfo>{
                "display_name": "Currency",
                "short_desc": "The currency code that amounts should be reported in",
                "desc": "The currency code that amounts should be reported in",
                "type": AbstractDataProviderTypeMap."string",
                "example_value": "EUR",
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
            "type": "MewsRestOrderItemsTableDataProvider",
            "desc": "Mews order items data",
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
            "ChargedUtc": True,
            "ConsumedUtc": True,
            "CanceledUtc": True,
            "ClosedUtc": True,
        };

        #! Fields supporting list equality comparisons
        const EqualityListFields = {
            "EnterpriseId": True,
            "OrderItemId": True,
            "ServiceOrderId": True,
            "ServiceId": True,
            "BillId": True,
            "State": True,
            "AccountingState": True,
            "Type": True,
        };

        #! Fields supporting equality comparisons
        const EqualityFields = {
            "Currency": True,
        };

        #! Table API config
        const TableApiConfig = <MewsTableApiConfig>{
            "table": "orderitems",
            "path": "api/connector/v1/orderItems/getAll/POST",
            "body_key": "OrderItems",
            "comparison_fields": ComparisonFields,
            "equality_list_fields": EqualityListFields,
            "equality_fields": EqualityFields,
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
