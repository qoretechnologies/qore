# -*- mode: qore; indent-tabs-mode: nil -*-
/*  ZohoBooksSalesOrdersDataProvider.qc Copyright 2026 Qore Technologies, s.r.o. - MIT License */

public namespace ZohoBooksDataProvider {

public class ZohoBooksSalesOrdersDataProvider inherits ZohoBooksDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "salesorders",
            "desc": "Zoho Books sales orders",
            "type": "ZohoBooksSalesOrdersDataProvider",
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
    string getName() { return "salesorders"; }
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) { return new ZohoBooksSalesOrderDataType().getFields(); }
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        hash<auto> params;
        if (search_options.organization_id) {
            params.organization_id = search_options.organization_id;
        }
        hash<auto> response = doGet("/salesorders", params);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(response.salesorders ?? ()), where_cond, search_options);
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksCreateSalesOrderDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "create-salesorder", "desc": "Creates a sales order", "type": "ZohoBooksCreateSalesOrderDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "create-salesorder"; }
    private *AbstractDataProviderType getRequestTypeImpl() { return new ZohoBooksCreateSalesorderRequestDataType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksSalesOrderDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        hash<auto> response = doPost("/salesorders", req, org_id);
        return response.salesorder;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksUpdateSalesOrderDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "update-salesorder", "desc": "Updates a sales order", "type": "ZohoBooksUpdateSalesOrderDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "update-salesorder"; }
    private *AbstractDataProviderType getRequestTypeImpl() { return new ZohoBooksUpdateSalesorderRequestDataType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksSalesOrderDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("salesorder_id", (remove req.salesorder_id) ?? request_options.salesorder_id, "update");
        hash<auto> response = doPut("/salesorders/" + id, req, org_id);
        return response.salesorder;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksDeleteSalesOrderDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "delete-salesorder", "desc": "Deletes a sales order", "type": "ZohoBooksDeleteSalesOrderDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "delete-salesorder"; }
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new ZohoBooksRecordRequestDataType("ZohoBooksDeleteSalesOrderRequest", "salesorder_id",
            "Sales order ID", "The sales order to delete");
    }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksMessageDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("salesorder_id", req.salesorder_id ?? request_options.salesorder_id, "delete");
        return doDelete("/salesorders/" + id, org_id);
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksGetSalesOrderDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "get-salesorder", "desc": "Gets a sales order", "type": "ZohoBooksGetSalesOrderDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "get-salesorder"; }
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new ZohoBooksRecordRequestDataType("ZohoBooksGetSalesOrderRequest", "salesorder_id", "Sales order ID",
            "The sales order to retrieve");
    }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksSalesOrderDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("salesorder_id", req.salesorder_id ?? request_options.salesorder_id, "get");
        hash<auto> response = doGet("/salesorders/" + id, NOTHING, org_id);
        return response.salesorder;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

}
