# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore WooCommerceDataProvider module definition

/*  WooCommerceOrdersDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the WooCommerceDataProvider module
public namespace WooCommerceDataProvider {

#! WooCommerce orders collection data provider
public class WooCommerceOrdersDataProvider inherits WooCommerceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "orders",
            "desc": "WooCommerce orders data provider; list and search orders",
            "type": "WooCommerceOrdersDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "has_record": True,
            "supports_children": True,
            "children_can_support_apis": True,
            "search_options": SearchOptions,
            "constructor_options": ConstructorOptions,
            "record_requires_search_options": True,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "id": <DataProviderOptionInfo>{
                "display_name": "Order ID",
                "short_desc": "The order ID",
                "type": AbstractDataProviderType::get(IntType),
                "desc": "The unique identifier of the order to retrieve; other filters are not used with it",
            },
            "status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by order status",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter orders by status",
                "allowed_values": OrderStatusAllowedValues,
            },
            "customer": <DataProviderOptionInfo>{
                "display_name": "Customer",
                "short_desc": "Filter by customer ID",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Filter orders by customer ID",
                "ref_data": "customers",
            },
            "product": <DataProviderOptionInfo>{
                "display_name": "Product",
                "short_desc": "Filter by product ID",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Filter orders that contain a specific product ID",
            },
            "after": <DataProviderOptionInfo>{
                "display_name": "After",
                "short_desc": "Filter by date (after)",
                "type": AbstractDataProviderType::get(DateOrNothingType),
                "desc": "Limit response to orders placed after the given date",
            },
            "before": <DataProviderOptionInfo>{
                "display_name": "Before",
                "short_desc": "Filter by date (before)",
                "type": AbstractDataProviderType::get(DateOrNothingType),
                "desc": "Limit response to orders placed before the given date",
            },
            "search": <DataProviderOptionInfo>{
                "display_name": "Search",
                "short_desc": "Search orders",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Limit results to those matching a search string",
            },
            "per_page": <DataProviderOptionInfo>{
                "display_name": "Per page",
                "short_desc": "Results per page",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Maximum number of items to return per page (max 100)",
            },
            "page": <DataProviderOptionInfo>{
                "display_name": "Page",
                "short_desc": "Page number",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Current page of the collection (starting at 1)",
            },
            "order": <DataProviderOptionInfo>{
                "display_name": "Order",
                "short_desc": "Sort order",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Sort ascending or descending",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "asc", "desc": "Ascending"},
                    <AllowedValueInfo>{"value": "desc", "desc": "Descending"},
                ),
            },
            "orderby": <DataProviderOptionInfo>{
                "display_name": "Order by",
                "short_desc": "Sort by field",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Sort collection by the given attribute",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "date", "desc": "Sort by date"},
                    <AllowedValueInfo>{"value": "id", "desc": "Sort by ID"},
                    <AllowedValueInfo>{"value": "include", "desc": "Sort by include"},
                    <AllowedValueInfo>{"value": "title", "desc": "Sort by title"},
                    <AllowedValueInfo>{"value": "slug", "desc": "Sort by slug"},
                ),
            },
            "modified_after": <DataProviderOptionInfo>{
                "display_name": "Modified after",
                "short_desc": "Filter by modification date (after)",
                "type": AbstractDataProviderType::get(DateOrNothingType),
                "desc": "Limit response to orders modified after the given date",
            },
            "modified_before": <DataProviderOptionInfo>{
                "display_name": "Modified before",
                "short_desc": "Filter by modification date (before)",
                "type": AbstractDataProviderType::get(DateOrNothingType),
                "desc": "Limit response to orders modified before the given date",
            },
            "dates_are_gmt": <DataProviderOptionInfo>{
                "display_name": "Dates are GMT",
                "short_desc": "Interpret date filters as GMT",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "If `True`, the `after`/`before`/`modified_after`/`modified_before` filters are "
                    "interpreted as GMT timestamps",
            },
            "include": <DataProviderOptionInfo>{
                "display_name": "Include",
                "short_desc": "Include only specific order IDs",
                "type": new ListDataType("OrderIncludeIds", SoftIntType, True),
                "desc": "Limit results to the specified order IDs",
            },
            "exclude": <DataProviderOptionInfo>{
                "display_name": "Exclude",
                "short_desc": "Exclude specific order IDs",
                "type": new ListDataType("OrderExcludeIds", SoftIntType, True),
                "desc": "Exclude the specified order IDs from the result set",
            },
            "parent": <DataProviderOptionInfo>{
                "display_name": "Parent",
                "short_desc": "Include only orders with these parent IDs",
                "type": new ListDataType("OrderParentIds", SoftIntType, True),
                "desc": "Limit results to orders whose `parent_id` is in this list",
            },
            "parent_exclude": <DataProviderOptionInfo>{
                "display_name": "Parent exclude",
                "short_desc": "Exclude orders with these parent IDs",
                "type": new ListDataType("OrderParentExcludeIds", SoftIntType, True),
                "desc": "Exclude orders whose `parent_id` is in this list",
            },
        };
    }

    private {
        #! Record type
        static WooCommerceOrderDataType recordType();
    }

    #! Creates the object with a REST client
    constructor(WooCommerceRestClient::WooCommerceRestClientIo rest)
            : WooCommerceDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(WooCommerceRestClient::WooCommerceRestConnection conn) : WooCommerceDataProviderBase(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : WooCommerceDataProviderBase(options) {
    }

    #! Returns the provider name
    string getName() {
        return "orders";
    }

    #! Returns the provider description
    *string getDesc() {
        return "WooCommerce orders data provider; list and search orders";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Searches for orders
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (search_options.hasKey("id")) {
            return getRecordById("orders", where_cond, search_options, recordType.getFields());
        }
        hash<auto> params = {} + search_options;
        if (!params.per_page) {
            params.per_page = DefaultPageSize;
        }
        foreach string key in (("after", "before", "modified_after", "modified_before")) {
            if (params{key}) {
                params{key} = format_date("YYYY-MM-DDTHH:mm:SS", params{key});
            }
        }
        auto result = doGet("orders", params);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(result.typeCode() == NT_LIST ? result : ()),
            where_cond, search_options, recordType.getFields());
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace WooCommerceDataProvider
