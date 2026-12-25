# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file BaseLinkerOrdersDataProvider.qc BaseLinker orders collection data provider
/*  Copyright (C) 2026 Qore Technologies, s.r.o. MIT licensed. */

#! Contains all public definitions in the BaseLinkerDataProvider module
public namespace BaseLinkerDataProvider {

#! BaseLinker orders collection data provider (<tt>getOrders</tt>)
/** Uses BaseLinker's cursor-based pagination: walks forward by bumping
    <tt>id_from</tt> to one past the last <tt>order_id</tt> seen; stops when a page returns
    fewer than @ref OrdersPageSize rows or when the caller-supplied <tt>limit</tt>
    is exhausted.
*/
public class BaseLinkerOrdersDataProvider inherits BaseLinkerDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "orders",
            "desc": "List and search BaseLinker orders (`getOrders`). Supports cursor-based "
                "pagination via `id_from`; supply `order_id` to fetch a single order.",
            "type": "BaseLinkerOrdersDataProvider",
            "has_record": True,
            "supports_read": True,
            "supports_native_search": True,
            "supports_children": True,
            "children_can_support_apis": True,
            "search_options": GenericRecordSearchOptions + SearchOptions,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Action-provider children reachable via \c getChildProvider()
        const ChildMap = {
            "add-order":
                Class::forName("BaseLinkerDataProvider::BaseLinkerAddOrderDataProvider"),
            "set-order-fields":
                Class::forName("BaseLinkerDataProvider::BaseLinkerSetOrderFieldsDataProvider"),
            "set-order-status":
                Class::forName("BaseLinkerDataProvider::BaseLinkerSetOrderStatusDataProvider"),
            "set-order-payment":
                Class::forName("BaseLinkerDataProvider::BaseLinkerSetOrderPaymentDataProvider"),
            "delete-order":
                Class::forName("BaseLinkerDataProvider::BaseLinkerDeleteOrdersDataProvider"),
            "add-order-product":
                Class::forName("BaseLinkerDataProvider::BaseLinkerAddOrderProductDataProvider"),
            "set-order-product-fields":
                Class::forName("BaseLinkerDataProvider::BaseLinkerSetOrderProductFieldsDataProvider"),
            "delete-order-product":
                Class::forName("BaseLinkerDataProvider::BaseLinkerDeleteOrderProductDataProvider"),
        };

        #! Search options exposed for <tt>list-orders</tt> and <tt>get-order</tt>
        const SearchOptions = {
            "order_id": <DataProviderOptionInfo>{
                "display_name": "Order ID",
                "short_desc": "Fetch a single order by ID",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "If supplied, only the matching order is returned.",
                "ref_data": "orders",
            },
            "date_confirmed_from": <DataProviderOptionInfo>{
                "display_name": "Date confirmed from",
                "short_desc": "Filter by confirmation date/time",
                "type": AbstractDataProviderType::get(DateOrNothingType),
                "desc": "Return orders confirmed at or after this date/time. The date is "
                    "converted to Unix seconds before being passed to the BaseLinker API.",
            },
            "date_from": <DataProviderOptionInfo>{
                "display_name": "Date from",
                "short_desc": "Filter by creation date/time",
                "type": AbstractDataProviderType::get(DateOrNothingType),
                "desc": "Return orders created at or after this date/time. The date is "
                    "converted to Unix seconds before being passed to the BaseLinker API.",
            },
            "id_from": <DataProviderOptionInfo>{
                "display_name": "ID from",
                "short_desc": "Starting order ID for cursor pagination",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Pagination cursor: return orders with `order_id` greater than or "
                    "equal to this value.",
            },
            "get_unconfirmed_orders": <DataProviderOptionInfo>{
                "display_name": "Include unconfirmed orders",
                "short_desc": "Return unconfirmed orders too",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "When `True`, unconfirmed orders are included in the result set. "
                    "Default (unspecified) returns only confirmed orders.",
                "preselected": True,
            },
            "include_custom_extra_fields": <DataProviderOptionInfo>{
                "display_name": "Include custom extra fields",
                "short_desc": "Include custom extra fields",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "When `True`, custom extra fields are included in the response.",
            },
            "status_id": <DataProviderOptionInfo>{
                "display_name": "Status ID",
                "short_desc": "Filter by order status",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Only return orders in the given status.",
                "ref_data": "order_statuses",
            },
            "filter_email": <DataProviderOptionInfo>{
                "display_name": "Filter email",
                "short_desc": "Filter by customer email",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Return orders whose customer email matches the given value.",
            },
            "filter_order_source": <DataProviderOptionInfo>{
                "display_name": "Filter order source",
                "short_desc": "Filter by source channel",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Return orders originating from a specific source channel.",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "ebay", "display_name": "eBay"},
                    <AllowedValueInfo>{"value": "amazon", "display_name": "Amazon"},
                    <AllowedValueInfo>{"value": "allegro", "display_name": "Allegro"},
                    <AllowedValueInfo>{"value": "shop", "display_name": "Shop"},
                    <AllowedValueInfo>{"value": "personal", "display_name": "Personal"},
                ),
            },
            "filter_order_source_id": <DataProviderOptionInfo>{
                "display_name": "Filter order source ID",
                "short_desc": "Filter by specific source ID",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Return orders from a specific source instance ID.",
            },
            "filter_shop_order_id": <DataProviderOptionInfo>{
                "display_name": "Filter shop order ID",
                "short_desc": "Filter by shop order identifier",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Return the order(s) whose shop-side identifier matches this value.",
            },
            "filter_external_order_id": <DataProviderOptionInfo>{
                "display_name": "Filter external order ID",
                "short_desc": "Filter by marketplace/shop original order ID",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Return orders whose external (marketplace/shop) order identifier "
                    "matches this value.",
            },
            "include_commission_data": <DataProviderOptionInfo>{
                "display_name": "Include commission data",
                "short_desc": "Include marketplace commission information",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "When `True`, commission data is included in the response.",
            },
            "include_connect_data": <DataProviderOptionInfo>{
                "display_name": "Include Connect data",
                "short_desc": "Include Base Connect / contractor data",
                "type": AbstractDataProviderType::get(SoftBoolOrNothingType),
                "desc": "When `True`, Base Connect and contractor data is included in the "
                    "response.",
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum results",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Maximum number of records to return across all cursor pages.",
                "preselected": True,
                "default_value": 100,
            },
        };
    }

    #! Creates the object with an async REST client
    constructor(*RestClientIo::RestClientIo rest) : BaseLinkerDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(BaseLinkerRestClient::BaseLinkerRestConnection conn)
            : BaseLinkerDataProviderBase(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : BaseLinkerDataProviderBase(options) {
    }

    #! Returns the provider name
    string getName() {
        return "orders";
    }

    #! Returns the provider description
    *string getDesc() {
        return ProviderInfo.desc;
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return (new BaseLinkerOrderDataType()).getFields();
    }

    #! Returns the names of the action-provider children
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns an action-provider child by name
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (cls) {
            return cls.newObject(rest);
        }
    }

    #! Executes the search
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        list<auto> records = ();
        *hash<string, AbstractDataField> record_type = (new BaseLinkerOrderDataType()).getFields();
        *int target = AbstractDataProvider::getTargetRecordCount(search_options);
        *softint id_from = search_options.id_from;

        # Build a reusable base params hash (everything except the cursor/limit)
        hash<auto> base_params = {};
        if (exists search_options.order_id) {
            base_params.order_id = int(search_options.order_id);
        }
        if (exists search_options.date_confirmed_from) {
            base_params.date_confirmed_from =
                int(get_epoch_seconds(search_options.date_confirmed_from));
        }
        if (exists search_options.date_from) {
            base_params.date_from = int(get_epoch_seconds(search_options.date_from));
        }
        if (exists search_options.get_unconfirmed_orders) {
            base_params.get_unconfirmed_orders = boolean(search_options.get_unconfirmed_orders);
        }
        if (exists search_options.include_custom_extra_fields) {
            base_params.include_custom_extra_fields =
                boolean(search_options.include_custom_extra_fields);
        }
        if (exists search_options.status_id) {
            base_params.status_id = int(search_options.status_id);
        }
        if (exists search_options.filter_email) {
            base_params.filter_email = search_options.filter_email;
        }
        if (exists search_options.filter_order_source) {
            base_params.filter_order_source = search_options.filter_order_source;
        }
        if (exists search_options.filter_order_source_id) {
            base_params.filter_order_source_id = int(search_options.filter_order_source_id);
        }
        if (exists search_options.filter_shop_order_id) {
            base_params.filter_shop_order_id = int(search_options.filter_shop_order_id);
        }
        if (exists search_options.filter_external_order_id) {
            base_params.filter_external_order_id = search_options.filter_external_order_id;
        }
        if (exists search_options.include_commission_data) {
            base_params.include_commission_data =
                boolean(search_options.include_commission_data);
        }
        if (exists search_options.include_connect_data) {
            base_params.include_connect_data = boolean(search_options.include_connect_data);
        }

        # Single-order fast path: one call, no pagination
        if (exists search_options.order_id) {
            hash<auto> response = callMethod("getOrders", base_params);
            records = map convertEpochFields($1), (response.orders ?? ());
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond,
                search_options, record_type);
        }

        int matched = 0;
        hash<string, bool> seen_tokens = {};
        if (exists id_from) {
            seen_tokens{string(id_from)} = True;
        }
        int page_num = 0;
        while (True) {
            hash<auto> params = base_params;
            if (exists id_from) {
                params.id_from = id_from;
            }
            hash<auto> response = callMethod("getOrders", params);
            list<auto> page = response.orders ?? ();
            if (!page) {
                break;
            }
            list<hash<auto>> converted = map convertEpochFields($1), page;
            records += converted;
            if (exists target) {
                matched += AbstractDataProvider::countMatchingRecords(converted, where_cond, record_type);
                if (matched >= target) {
                    break;
                }
            }
            if (page.size() < OrdersPageSize) {
                break;
            }
            # Advance cursor to one past the last order_id in the page
            id_from = int(page[page.size() - 1].order_id) + 1;
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(id_from), ++page_num);
        }

        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond,
            search_options, record_type);
    }

    #! Converts BaseLinker epoch-seconds fields in a record to absolute dates
    private static hash<auto> convertEpochFields(hash<auto> order) {
        foreach string key in (("date_confirmed", "date_add", "date_in_status")) {
            if (exists order{key} && order{key}.typeCode() == NT_INT) {
                order{key} = 1970-01-01Z + seconds(order{key});
            }
        }
        return order;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace BaseLinkerDataProvider
