# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SquarespaceTransactionsDataProvider.qc Squarespace transactions collection data provider

/*  SquarespaceTransactionsDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SquarespaceDataProvider module
public namespace SquarespaceDataProvider {

#! Squarespace transactions collection data provider
public class SquarespaceTransactionsDataProvider inherits SquarespaceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "transactions",
            "desc": "Squarespace transactions data provider for listing and searching transactions",
            "type": "SquarespaceTransactionsDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "supports_children": False,
            "children_can_support_apis": False,
            "constructor_options": ConstructorOptions,
            "search_options": GenericRecordSearchOptions + SearchOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "transaction_id": <DataProviderOptionInfo>{
                "display_name": "Transaction ID",
                "short_desc": "Get specific transaction(s) by ID",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Get specific transaction(s) by ID",
            },
            "modified_after": <DataProviderOptionInfo>{
                "display_name": "Modified after",
                "short_desc": "Filter by modification date",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Filter transactions modified after this datetime",
            },
            "modified_before": <DataProviderOptionInfo>{
                "display_name": "Modified before",
                "short_desc": "Filter by modification date",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Filter transactions modified before this datetime",
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum number of results",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Maximum number of results to return",
            },
        };
    }

    #! Creates the object with a REST client
    constructor(SquarespaceRestClient::SquarespaceRestClientIo rest) : SquarespaceDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "transactions";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Squarespace transactions data provider for listing and searching transactions";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return new SquarespaceTransactionDataType().getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        # If transaction_id provided, get single record
        if (search_options.transaction_id) {
            hash<auto> result = doGet("1.0/commerce/transactions/" + search_options.transaction_id);
            # the answer is one record, also with several IDs, because the action for one transaction takes only one
            if (result.documents.lsize() == 1) {
                result = result.documents[0] + result;
            }
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((result,)), where_cond, search_options);
        }

        # Build query params
        hash<auto> params;
        params += getModifiedParams(search_options.modified_after, search_options.modified_before);

        list<hash<auto>> all_records = fetchAllPages("1.0/commerce/transactions", "documents",
            params, AbstractDataProvider::getFetchLimit(where_cond, search_options), where_cond, search_options);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(all_records), where_cond,
            search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace SquarespaceDataProvider
