# -*- mode: qore; indent-tabs-mode: nil -*-
/*  ZohoBooksEstimatesDataProvider.qc Copyright 2026 Qore Technologies, s.r.o. - MIT License */

public namespace ZohoBooksDataProvider {

public class ZohoBooksEstimatesDataProvider inherits ZohoBooksDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "estimates",
            "desc": "Zoho Books estimates",
            "type": "ZohoBooksEstimatesDataProvider",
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
    string getName() { return "estimates"; }
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) { return new ZohoBooksEstimateDataType().getFields(); }
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        hash<auto> params;
        if (search_options.organization_id) {
            params.organization_id = search_options.organization_id;
        }
        hash<auto> response = doGet("/estimates", params);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(response.estimates ?? ()), where_cond, search_options);
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksCreateEstimateDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "create-estimate", "desc": "Creates an estimate", "type": "ZohoBooksCreateEstimateDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "create-estimate"; }
    private *AbstractDataProviderType getRequestTypeImpl() { return new ZohoBooksCreateEstimateRequestDataType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksEstimateDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        hash<auto> response = doPost("/estimates", req, org_id);
        return response.estimate;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksUpdateEstimateDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "update-estimate", "desc": "Updates an estimate", "type": "ZohoBooksUpdateEstimateDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "update-estimate"; }
    private *AbstractDataProviderType getRequestTypeImpl() { return new ZohoBooksUpdateEstimateRequestDataType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksEstimateDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("estimate_id", (remove req.estimate_id) ?? request_options.estimate_id, "update");
        hash<auto> response = doPut("/estimates/" + id, req, org_id);
        return response.estimate;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksGetEstimateDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "get-estimate", "desc": "Gets an estimate", "type": "ZohoBooksGetEstimateDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "get-estimate"; }
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new ZohoBooksRecordRequestDataType("ZohoBooksGetEstimateRequest", "estimate_id", "Estimate ID",
            "The estimate to retrieve");
    }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksEstimateDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("estimate_id", req.estimate_id ?? request_options.estimate_id, "get");
        hash<auto> response = doGet("/estimates/" + id, NOTHING, org_id);
        return response.estimate;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

}
