# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FreshBooksInvoicesDataProvider.qc FreshBooks invoices collection data provider

/*  FreshBooksInvoicesDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FreshBooksDataProvider module
public namespace FreshBooksDataProvider {

#! FreshBooks invoices collection data provider
public class FreshBooksInvoicesDataProvider inherits FreshBooksDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "invoices",
            "desc": "FreshBooks invoices data provider for listing and searching invoices",
            "type": "FreshBooksInvoicesDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "constructor_options": ConstructorOptions,
            "search_options": GenericRecordSearchOptions + SearchOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = FreshBooksDataProviderBase::AccountIdSearchOption + {
            "id": <DataProviderOptionInfo>{
                "display_name": "Invoice ID",
                "short_desc": "Get a specific invoice by ID",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Filter by invoice ID for single record lookup",
            },
            "customerid": <DataProviderOptionInfo>{
                "display_name": "Customer ID",
                "short_desc": "Filter by customer ID",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Filter invoices by customer ID",
            },
            "status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by invoice status",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Filter invoices by status code",
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum results",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Maximum number of results to return",
            },
        };
    }

    #! Creates the object with a REST client
    constructor(FreshBooksRestClient::FreshBooksRestClientIo rest) : FreshBooksDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "invoices";
    }

    #! Returns the provider description
    *string getDesc() {
        return "FreshBooks invoices data provider for listing and searching invoices";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        # the fields of the record type (issue #5838: AbstractDataProvider calls this method for them)
        return (new FreshBooksInvoiceDataType()).getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        *string account_id = search_options.account_id;

        # If id provided, get single record
        if (search_options.id) {
            hash<auto> result = doGet(accountPath(sprintf("/invoices/invoices/%d", search_options.id), account_id));
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((result.invoice,)),
                where_cond, search_options);
        }

        # Build query params from search options
        hash<auto> params;
        *int fetch_limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        if (fetch_limit) {
            params.per_page = fetch_limit;
        }
        if (search_options.customerid) {
            params."search[customerid]" = search_options.customerid;
        }
        if (search_options.status) {
            params."search[status]" = search_options.status;
        }

        # Fetch all pages
        *int target = AbstractDataProvider::getTargetRecordCount(search_options);
        int matched = 0;
        list<hash<auto>> all_records = ();
        int page = 1;
        hash<string, bool> seen_pages = {};
        while (True) {
            AbstractDataProvider::checkPaginationProgress(\seen_pages, string(page), page);
            params.page = page;
            hash<auto> result = doGet(accountPath("/invoices/invoices", account_id), params);
            if (result.invoices) {
                all_records += result.invoices;
                if (target > 0) {
                    matched += AbstractDataProvider::countMatchingRecords(result.invoices, where_cond);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            # Check if there are more pages
            if (page >= (result.pages ?? 1)) {
                break;
            }
            ++page;
        }

        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(all_records), where_cond, search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace FreshBooksDataProvider
