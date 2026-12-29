# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ZohoInvoiceDataProvider module definition

/*  ZohoInvoiceExpensesDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Zoho Invoice expenses data provider - lists and searches expenses
public class ZohoInvoiceExpensesDataProvider inherits ZohoInvoiceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "expenses",
            "desc": "Zoho Invoice expenses data provider",
            "type": "ZohoInvoiceExpensesDataProvider",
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
            "expense_id": <DataProviderOptionInfo>{
                "display_name": "Expense ID",
                "short_desc": "Get specific expense",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Get a specific expense by ID (for DPAT_FIND_SINGLE)",
            },
            "status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by status",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter expenses by status",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "unbilled", "desc": "Unbilled expenses"},
                    <AllowedValueInfo>{"value": "invoiced", "desc": "Invoiced expenses"},
                    <AllowedValueInfo>{"value": "reimbursed", "desc": "Reimbursed expenses"},
                    <AllowedValueInfo>{"value": "all", "desc": "All expenses"},
                ),
            },
            "customer_id": <DataProviderOptionInfo>{
                "display_name": "Customer ID",
                "short_desc": "Filter by customer",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter expenses by customer ID",
            },
            "account_id": <DataProviderOptionInfo>{
                "display_name": "Account ID",
                "short_desc": "Filter by account",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter expenses by expense account ID",
            },
            "date_start": <DataProviderOptionInfo>{
                "display_name": "Date start",
                "short_desc": "Filter by start date",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter expenses on or after this date (`YYYY-MM-DD`)",
            },
            "date_end": <DataProviderOptionInfo>{
                "display_name": "Date end",
                "short_desc": "Filter by end date",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter expenses on or before this date (`YYYY-MM-DD`)",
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
        return "expenses";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Zoho Invoice expenses data provider for listing and searching expenses";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return new ZohoInvoiceExpenseDataType().getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        # a search with the key of the ID is for one record (DPAT_FIND_SINGLE): an ID without a value is refused, so
        # that no other record is returned; without the key, it is a search for all records
        if (search_options.hasKey("expense_id")) {
            string id = getPathId("expense_id", search_options.expense_id, "get");
            hash<auto> response = doGet(sprintf("/expenses/%s", id), NOTHING,
                getRequiredOrganizationId(search_options.organization_id));
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((response.expense,)), where_cond, search_options);
        }

        # Build query parameters for listing expenses
        hash<auto> params;
        if (search_options.status) {
            params.status = search_options.status;
        }
        if (search_options.customer_id) {
            params.customer_id = search_options.customer_id;
        }
        if (search_options.account_id) {
            params.account_id = search_options.account_id;
        }
        if (search_options.date_start) {
            params.date_start = search_options.date_start;
        }
        if (search_options.date_end) {
            params.date_end = search_options.date_end;
        }
        if (search_options.page) {
            params.page = search_options.page;
        }
        if (search_options.per_page) {
            params.per_page = search_options.per_page;
        }

        hash<auto> response = doGet("/expenses", params, getSearchOrganizationId(search_options));
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(response.expenses ?? ()), where_cond, search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ZohoInvoiceDataProvider
