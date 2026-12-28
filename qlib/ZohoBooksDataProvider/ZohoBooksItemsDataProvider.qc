# -*- mode: qore; indent-tabs-mode: nil -*-
/*  ZohoBooksItemsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o. - MIT License */

public namespace ZohoBooksDataProvider {

public class ZohoBooksItemsDataProvider inherits ZohoBooksDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "items",
            "desc": "Zoho Books items",
            "type": "ZohoBooksItemsDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "has_record": True,
            "search_options": SearchOptions,
        };

        const SearchOptions = {
            "organization_id": <DataProviderOptionInfo>{
                "display_name": "Organization ID",
                "short_desc": "Zoho Books organization ID",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The organization ID (required for all Zoho Books API calls)",
                "required": True,
            },
        };
    }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "items"; }
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) { return new ZohoBooksItemDataType().getFields(); }
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        hash<auto> params;
        if (search_options.organization_id) {
            params.organization_id = search_options.organization_id;
        }
        hash<auto> response = doGet("/items", params);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(response.items ?? ()), where_cond, search_options);
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksCreateItemDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "create-item", "desc": "Creates an item", "type": "ZohoBooksCreateItemDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "create-item"; }
    private *AbstractDataProviderType getRequestTypeImpl() { return new ZohoBooksCreateItemRequestDataType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksItemDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        hash<auto> response = doPost("/items", req, org_id);
        return response.item;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksGetItemDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "get-item", "desc": "Gets an item", "type": "ZohoBooksGetItemDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "get-item"; }
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new ZohoBooksRecordRequestDataType("ZohoBooksGetItemRequest", "item_id", "Item ID",
            "The item to retrieve");
    }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksItemDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("item_id", req.item_id ?? request_options.item_id, "get");
        hash<auto> response = doGet("/items/" + id, NOTHING, org_id);
        return response.item;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

}
