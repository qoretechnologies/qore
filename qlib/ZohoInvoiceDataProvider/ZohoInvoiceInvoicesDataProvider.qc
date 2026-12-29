# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ZohoInvoiceDataProvider module definition

/*  ZohoInvoiceInvoicesDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Zoho Invoice invoices data provider - lists and searches invoices
public class ZohoInvoiceInvoicesDataProvider inherits ZohoInvoiceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "invoices",
            "desc": "Zoho Invoice invoices data provider",
            "type": "ZohoInvoiceInvoicesDataProvider",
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
            "invoice_id": <DataProviderOptionInfo>{
                "display_name": "Invoice ID",
                "short_desc": "Get specific invoice",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Get a specific invoice by ID (for DPAT_FIND_SINGLE)",
            },
            "status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by invoice status",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter invoices by status",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "draft", "desc": "Draft invoices"},
                    <AllowedValueInfo>{"value": "sent", "desc": "Sent invoices"},
                    <AllowedValueInfo>{"value": "overdue", "desc": "Overdue invoices"},
                    <AllowedValueInfo>{"value": "paid", "desc": "Paid invoices"},
                    <AllowedValueInfo>{"value": "void", "desc": "Voided invoices"},
                    <AllowedValueInfo>{"value": "unpaid", "desc": "Unpaid invoices"},
                    <AllowedValueInfo>{"value": "partially_paid", "desc": "Partially paid invoices"},
                ),
            },
            "customer_id": <DataProviderOptionInfo>{
                "display_name": "Customer ID",
                "short_desc": "Filter by customer",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter invoices by customer ID",
            },
            "date_start": <DataProviderOptionInfo>{
                "display_name": "Date start",
                "short_desc": "Filter by start date",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter invoices created on or after this date (`YYYY-MM-DD`)",
            },
            "date_end": <DataProviderOptionInfo>{
                "display_name": "Date end",
                "short_desc": "Filter by end date",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter invoices created on or before this date (`YYYY-MM-DD`)",
            },
            "invoice_number": <DataProviderOptionInfo>{
                "display_name": "Invoice number",
                "short_desc": "Filter by invoice number",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Search invoices by invoice number",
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
        return "invoices";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Zoho Invoice invoices data provider for listing and searching invoices";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return new ZohoInvoiceInvoiceDataType().getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        # a search with the key of the ID is for one record (DPAT_FIND_SINGLE): an ID without a value is refused, so
        # that no other record is returned; without the key, it is a search for all records
        if (search_options.hasKey("invoice_id")) {
            string id = getPathId("invoice_id", search_options.invoice_id, "get");
            hash<auto> response = doGet(sprintf("/invoices/%s", id), NOTHING,
                getRequiredOrganizationId(search_options.organization_id));
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((response.invoice,)), where_cond, search_options);
        }

        # Build query parameters for listing invoices
        hash<auto> params;
        if (search_options.status) {
            params.status = search_options.status;
        }
        if (search_options.customer_id) {
            params.customer_id = search_options.customer_id;
        }
        if (search_options.date_start) {
            params.date_start = search_options.date_start;
        }
        if (search_options.date_end) {
            params.date_end = search_options.date_end;
        }
        if (search_options.invoice_number) {
            params.invoice_number = search_options.invoice_number;
        }
        if (search_options.page) {
            params.page = search_options.page;
        }
        if (search_options.per_page) {
            params.per_page = search_options.per_page;
        }

        hash<auto> response = doGet("/invoices", params, getSearchOrganizationId(search_options));
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(response.invoices ?? ()), where_cond, search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ZohoInvoiceDataProvider
