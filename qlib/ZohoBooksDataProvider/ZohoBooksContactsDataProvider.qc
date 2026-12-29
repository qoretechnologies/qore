# -*- mode: qore; indent-tabs-mode: nil -*-
/*  ZohoBooksContactsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o. - MIT License */

public namespace ZohoBooksDataProvider {

public class ZohoBooksContactsDataProvider inherits ZohoBooksDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "contacts",
            "desc": "Zoho Books contacts",
            "type": "ZohoBooksContactsDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "has_record": True,
            "constructor_options": BaseConstructorOptions,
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
            "contact_type": <DataProviderOptionInfo>{
                "display_name": "Contact type",
                "short_desc": "Filter by contact type",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter contacts by type",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "customer", "desc": "Customer contacts"},
                    <AllowedValueInfo>{"value": "vendor", "desc": "Vendor contacts"},
                ),
            },
        };
    }

    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "contacts"; }
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) { return new ZohoBooksContactDataType().getFields(); }

    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        hash<auto> params;
        if (search_options.organization_id) {
            params.organization_id = search_options.organization_id;
        }
        if (search_options.contact_type) {
            params.contact_type = search_options.contact_type;
        }
        hash<auto> response = doGet("/contacts", params);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(response.contacts ?? ()), where_cond, search_options);
    }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksCreateContactDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "create-contact", "desc": "Creates a contact", "type": "ZohoBooksCreateContactDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "create-contact"; }
    private *AbstractDataProviderType getRequestTypeImpl() { return new ZohoBooksCreateContactRequestDataType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksContactDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        hash<auto> response = doPost("/contacts", req, org_id);
        return response.contact;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksUpdateContactDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "update-contact", "desc": "Updates a contact", "type": "ZohoBooksUpdateContactDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "update-contact"; }
    private *AbstractDataProviderType getRequestTypeImpl() { return new ZohoBooksUpdateContactRequestDataType(); }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksContactDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("contact_id", (remove req.contact_id) ?? request_options.contact_id, "update");
        hash<auto> response = doPut("/contacts/" + id, req, org_id);
        return response.contact;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

public class ZohoBooksGetContactDataProvider inherits ZohoBooksDataProviderBase {
    public { const ProviderInfo = <DataProviderInfo>{"name": "get-contact", "desc": "Gets a contact", "type": "ZohoBooksGetContactDataProvider", "supports_request": True}; }
    constructor(ZohoBooksRestClient::ZohoBooksRestClientIo rest) : ZohoBooksDataProviderBase(rest) {}
    string getName() { return "get-contact"; }
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new ZohoBooksRecordRequestDataType("ZohoBooksGetContactRequest", "contact_id", "Contact ID",
            "The contact to retrieve");
    }
    private *AbstractDataProviderType getResponseTypeImpl() { return new ZohoBooksContactDataType(); }
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("contact_id", req.contact_id ?? request_options.contact_id, "get");
        hash<auto> response = doGet("/contacts/" + id, NOTHING, org_id);
        return response.contact;
    }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}

}
