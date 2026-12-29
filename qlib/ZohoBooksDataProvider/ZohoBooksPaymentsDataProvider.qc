# -*- mode: qore; indent-tabs-mode: nil -*-
/*  ZohoBooksPaymentsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o. - MIT License */

public namespace ZohoBooksDataProvider {

public class ZohoBooksPaymentsDataProvider inherits ZohoBooksDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "payments",
            "desc": "Zoho Books payments",
            "type": "ZohoBooksPaymentsDataProvider",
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
    string getName() { return "payments"; }
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) { return new ZohoBooksPaymentDataType().getFields(); }
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        hash<auto> params;
        if (search_options.organization_id) {
            params.organization_id = search_options.organization_id;
        }
        hash<auto> response = doGet("/customerpayments", params);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(response.customerpayments ?? ()), where_cond, search_options);
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksCreatePaymentDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "create-payment", "desc": "Creates a payment", "type": "ZohoBooksCreatePaymentDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "create-payment"; }
    private *AbstractDataProviderType getRequestTypeImpl() { return new ZohoBooksCreatePaymentRequestDataType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksPaymentDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        hash<auto> response = doPost("/customerpayments", req, org_id);
        return response.payment;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksUpdatePaymentDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "update-payment", "desc": "Updates a payment", "type": "ZohoBooksUpdatePaymentDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "update-payment"; }
    private *AbstractDataProviderType getRequestTypeImpl() { return new ZohoBooksUpdatePaymentRequestDataType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksPaymentDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("payment_id", (remove req.payment_id) ?? request_options.payment_id, "update");
        hash<auto> response = doPut("/customerpayments/" + id, req, org_id);
        return response.payment;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksDeletePaymentDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "delete-payment", "desc": "Deletes a payment", "type": "ZohoBooksDeletePaymentDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "delete-payment"; }
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new ZohoBooksRecordRequestDataType("ZohoBooksDeletePaymentRequest", "payment_id", "Payment ID",
            "The payment to delete");
    }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksMessageDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("payment_id", req.payment_id ?? request_options.payment_id, "delete");
        return doDelete("/customerpayments/" + id, org_id);
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksGetPaymentDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "get-payment", "desc": "Gets a payment", "type": "ZohoBooksGetPaymentDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "get-payment"; }
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new ZohoBooksRecordRequestDataType("ZohoBooksGetPaymentRequest", "payment_id", "Payment ID",
            "The payment to retrieve");
    }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksPaymentDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("payment_id", req.payment_id ?? request_options.payment_id, "get");
        hash<auto> response = doGet("/customerpayments/" + id, NOTHING, org_id);
        return response.payment;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

}
