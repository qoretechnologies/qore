# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file BaseLinkerInventoryStockDataProvider.qc BaseLinker inventory stock collection
/*  Copyright (C) 2026 Qore Technologies, s.r.o. MIT licensed. */

#! Contains all public definitions in the BaseLinkerDataProvider module
public namespace BaseLinkerDataProvider {

#! BaseLinker inventory stock collection data provider (<tt>getInventoryProductsStock</tt>)
/** @note BaseLinker's RPC API returns no continuation flag or total count; a page with fewer than
    @ref InventoryProductsPageSize rows is the API's end-of-results signal.
*/
public class BaseLinkerInventoryStockDataProvider inherits BaseLinkerDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "inventory-stock",
            "desc": "List BaseLinker inventory product stock levels "
                "(`getInventoryProductsStock`). Page-number pagination.",
            "type": "BaseLinkerInventoryStockDataProvider",
            "has_record": True,
            "supports_read": True,
            "supports_children": True,
            "children_can_support_apis": True,
            "search_options": GenericRecordSearchOptions + SearchOptions,
            "constructor_options": ConstructorOptions,
        };

        const ConstructorOptions = BaseConstructorOptions;

        const ChildMap = {
            "update-inventory-stock":
                Class::forName("BaseLinkerDataProvider::BaseLinkerUpdateInventoryProductsStockDataProvider"),
        };

        const SearchOptions = {
            "inventory_id": <DataProviderOptionInfo>{
                "display_name": "Inventory ID",
                "short_desc": "BaseLinker inventory identifier",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The catalog to list stock levels from.",
                "required": True,
                "ref_data": "inventories",
            },
            "page": <DataProviderOptionInfo>{
                "display_name": "Page",
                "short_desc": "Starting page number",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Page number for pagination (starting at 1).",
                "preselected": True,
                "default_value": 1,
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum results across pages",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Overall maximum number of records returned.",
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

    string getName() { return "inventory-stock"; }
    *string getDesc() { return ProviderInfo.desc; }

    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return (new BaseLinkerInventoryStockDataType()).getFields();
    }

    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (cls) {
            return cls.newObject(rest);
        }
    }

    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        if (!exists search_options.inventory_id) {
            throw "BASELINKER-SEARCH-ERROR", "`inventory_id` search option is required";
        }
        list<auto> records = ();
        *hash<string, AbstractDataField> record_type = (new BaseLinkerInventoryStockDataType()).getFields();
        *int target = AbstractDataProvider::getTargetRecordCount(search_options);
        int page = search_options.page ? search_options.page.toInt() : 1;

        int matched = 0;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;
        while (True) {
            hash<auto> response = callMethod("getInventoryProductsStock", {
                "inventory_id": search_options.inventory_id,
                "page": page,
            });
            *hash<auto> products = response.products;
            if (!products) {
                break;
            }
            list<hash<auto>> page_records = ();
            foreach string pid in (keys products) {
                auto stock_map = products{pid};
                hash<auto!> rec = {"product_id": pid};
                if (stock_map.typeCode() == NT_HASH) {
                    rec += {"stock": stock_map};
                }
                page_records += rec;
            }
            records += page_records;
            if (exists target) {
                matched += AbstractDataProvider::countMatchingRecords(page_records, where_cond, record_type);
                if (matched >= target) {
                    break;
                }
            }
            if (page_records.size() < InventoryProductsPageSize) {
                break;
            }
            ++page;
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(page), ++page_num);
        }

        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond,
            search_options, record_type);
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace BaseLinkerDataProvider
