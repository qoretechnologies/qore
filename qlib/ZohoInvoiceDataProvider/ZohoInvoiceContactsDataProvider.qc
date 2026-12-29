# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ZohoInvoiceDataProvider module definition

/*  ZohoInvoiceContactsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ZohoInvoiceDataProvider module
public namespace ZohoInvoiceDataProvider {

#! Zoho Invoice contacts data provider - lists and searches contacts
public class ZohoInvoiceContactsDataProvider inherits ZohoInvoiceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "contacts",
            "desc": "Zoho Invoice contacts data provider",
            "type": "ZohoInvoiceContactsDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "has_record": True,
            "constructor_options": ConstructorOptions,
            "search_options": SearchOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "organization_id": <DataProviderOptionInfo>{
                "display_name": "Organization",
                "short_desc": "Zoho Invoice organization",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "The ID of the Zoho Invoice organization whose records are returned; if there is none, that of "
                    "the REST client is used. A search for one record requires one of them",
            },
            "contact_id": <DataProviderOptionInfo>{
                "display_name": "Contact ID",
                "short_desc": "Get specific contact",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Get a specific contact by ID (for DPAT_FIND_SINGLE)",
            },
            "status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by status",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter contacts by status",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "active", "desc": "Active contacts"},
                    <AllowedValueInfo>{"value": "inactive", "desc": "Inactive contacts"},
                    <AllowedValueInfo>{"value": "duplicate", "desc": "Duplicate contacts"},
                    <AllowedValueInfo>{"value": "all", "desc": "All contacts"},
                ),
            },
            "contact_name": <DataProviderOptionInfo>{
                "display_name": "Contact name",
                "short_desc": "Search by name",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Search contacts by name (partial match)",
            },
            "company_name": <DataProviderOptionInfo>{
                "display_name": "Company name",
                "short_desc": "Search by company",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Search contacts by company name (partial match)",
            },
            "email": <DataProviderOptionInfo>{
                "display_name": "Email",
                "short_desc": "Search by email",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Search contacts by email address",
            },
            "page": <DataProviderOptionInfo>{
                "display_name": "Page",
                "short_desc": "Page number",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Page number for pagination",
            },
            "per_page": <DataProviderOptionInfo>{
                "display_name": "Per page",
                "short_desc": "Results per page",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Number of results per page (max 200)",
            },
        };
    }

    #! Creates the object with a REST client
    constructor(ZohoInvoiceRestClient::ZohoInvoiceRestClientIo rest) : ZohoInvoiceDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "contacts";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Zoho Invoice contacts data provider for listing and searching contacts";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return new ZohoInvoiceContactDataType().getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        # a search with the key of the ID is for one record (DPAT_FIND_SINGLE): an ID without a value is refused, so
        # that no other record is returned; without the key, it is a search for all records
        if (search_options.hasKey("contact_id")) {
            string id = getPathId("contact_id", search_options.contact_id, "get");
            hash<auto> response = doGet(sprintf("/contacts/%s", id), NOTHING,
                getRequiredOrganizationId(search_options.organization_id));
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((response.contact,)), where_cond, search_options);
        }

        # Build query parameters for listing contacts
        hash<auto> params;
        if (search_options.status) {
            params.status = search_options.status;
        }
        if (search_options.contact_name) {
            params.contact_name = search_options.contact_name;
        }
        if (search_options.company_name) {
            params.company_name = search_options.company_name;
        }
        if (search_options.email) {
            params.email = search_options.email;
        }
        if (search_options.page) {
            params.page = search_options.page;
        }
        if (search_options.per_page) {
            params.per_page = search_options.per_page;
        }

        hash<auto> response = doGet("/contacts", params, getSearchOrganizationId(search_options));
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(response.contacts ?? ()), where_cond, search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ZohoInvoiceDataProvider
