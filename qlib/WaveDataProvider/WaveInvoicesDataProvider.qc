# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore WaveDataProvider module definition

/*  WaveInvoicesDataProvider.qc Copyright 2025 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the WaveDataProvider module
public namespace WaveDataProvider {

#! Wave invoices collection data provider
public class WaveInvoicesDataProvider inherits WaveDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "invoices",
            "desc": "Wave invoices data provider",
            "type": "WaveInvoicesDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "has_record": True,
            "search_options": GenericRecordSearchOptions + SearchOptions,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "businessId": <DataProviderOptionInfo>{
                "display_name": "Business",
                "short_desc": "The business to list invoices for",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The ID of the business to list invoices for (required)",
            },
            "id": <DataProviderOptionInfo>{
                "display_name": "Invoice ID",
                "short_desc": "Get a specific invoice by ID",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "The ID of a specific invoice to retrieve",
            },
            "status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by invoice status",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter invoices by status",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Draft",
                        "short_desc": "Draft invoices",
                        "desc": "Invoices in draft status",
                        "value": "DRAFT",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Saved",
                        "short_desc": "Saved invoices",
                        "desc": "Invoices that have been saved",
                        "value": "SAVED",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Sent",
                        "short_desc": "Sent invoices",
                        "desc": "Invoices that have been sent",
                        "value": "SENT",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Overdue",
                        "short_desc": "Overdue invoices",
                        "desc": "Invoices that are past due",
                        "value": "OVERDUE",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Paid",
                        "short_desc": "Paid invoices",
                        "desc": "Invoices that have been fully paid",
                        "value": "PAID",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Partial",
                        "short_desc": "Partially paid invoices",
                        "desc": "Invoices that have been partially paid",
                        "value": "PARTIAL",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Unpaid",
                        "short_desc": "Unpaid invoices",
                        "desc": "Invoices that have not been paid",
                        "value": "UNPAID",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Viewed",
                        "short_desc": "Viewed invoices",
                        "desc": "Invoices that have been viewed by the customer",
                        "value": "VIEWED",
                    },
                ),
            },
            "invoiceNumber": <DataProviderOptionInfo>{
                "display_name": "Invoice number",
                "short_desc": "Filter by invoice number",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter invoices by invoice number",
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum number of results",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Maximum number of results to return",
            },
        };
    }

    private {
        #! Record type
        static WaveInvoiceDataType recordType();
    }

    #! Creates the object with a REST client
    constructor(WaveRestClient::WaveRestClientIo rest) : WaveDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(WaveRestClient::WaveRestConnection conn) : WaveDataProviderBase(conn) {
    }

    #! Returns the provider name
    string getName() {
        return "invoices";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Wave invoices collection data provider";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Searches for invoices
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options,
                recordType.getFields());
        }
        # Get a single invoice by ID
        if (search_options.id) {
            *hash<auto> invoice;
            try {
                hash<auto> data = doGraphQL(GetInvoiceQuery, {
                    "businessId": search_options.businessId,
                    "invoiceId": search_options.id,
                });
                invoice = data.business.invoice;
            } catch (hash<ExceptionInfo> ex) {
                # Wave API throws NOT_FOUND for non-existent invoice IDs
                if (ex.err == "GRAPHQL-ERROR" && ex.arg[0].extensions.code == "NOT_FOUND") {
                    invoice = NOTHING;
                } else {
                    rethrow;
                }
            }
            if (!invoice) {
                return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()),
                    where_cond, search_options, recordType.getFields());
            }
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((flattenEdges(invoice),)),
                where_cond, search_options, recordType.getFields());
        }

        # Filter by invoice number client-side (Wave has no server-side invoice number filter)
        if (search_options.invoiceNumber) {
            list<hash<auto>> results = ();
            hash<auto> vars = {"businessId": search_options.businessId, "page": 1, "pageSize": 100};
            hash<string, bool> seen_tokens = {};
            int page_num = 0;
            while (True) {
                hash<auto> response = rest.graphql(ListInvoicesQuery, vars);
                if (response.body.errors) {
                    throw "GRAPHQL-ERROR", response.body.errors[0].message, response.body.errors;
                }
                *hash<auto> invoices = response.body.data.business.invoices;
                if (!invoices) {
                    break;
                }
                foreach hash<auto> edge in (invoices.edges ?? ()) {
                    hash<auto> invoice = flattenEdges(edge.node);
                    if (invoice.invoiceNumber == search_options.invoiceNumber) {
                        # Also apply status filter if set
                        if (!search_options.status || invoice.status == search_options.status) {
                            results += invoice;
                        }
                        break;  # Invoice numbers are unique
                    }
                }
                # Stop if we found a match (invoice numbers are unique)
                if (results.size()) {
                    break;
                }
                if (!invoices.pageInfo || vars.page >= invoices.pageInfo.totalPages) {
                    break;
                }
                vars.page++;
                AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(vars.page), ++page_num);
            }
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(results),
                where_cond, search_options, recordType.getFields());
        }

        # Filter by status client-side if specified
        if (search_options.status) {
            list<hash<auto>> results = ();
            *int target = AbstractDataProvider::getTargetRecordCount(search_options);
            int matched = 0;
            hash<auto> vars = {"businessId": search_options.businessId, "page": 1, "pageSize": 100};
            hash<string, bool> seen_tokens = {};
            int page_num = 0;
            while (True) {
                hash<auto> response = rest.graphql(ListInvoicesQuery, vars);
                if (response.body.errors) {
                    throw "GRAPHQL-ERROR", response.body.errors[0].message, response.body.errors;
                }
                *hash<auto> invoices = response.body.data.business.invoices;
                if (!invoices || !invoices.edges || !invoices.edges.size()) {
                    break;
                }
                list<hash<auto>> page_matches = ();
                foreach hash<auto> edge in (invoices.edges) {
                    hash<auto> invoice = flattenEdges(edge.node);
                    if (invoice.status == search_options.status) {
                        page_matches += invoice;
                    }
                }
                if (page_matches) {
                    results += page_matches;
                    if (target > 0) {
                        matched += AbstractDataProvider::countMatchingRecords(page_matches, where_cond,
                            recordType.getFields());
                        if (matched >= target) {
                            break;
                        }
                    }
                }
                if (!invoices.pageInfo || vars.page >= invoices.pageInfo.totalPages) {
                    break;
                }
                vars.page++;
                AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(vars.page), ++page_num);
            }
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(results),
                where_cond, search_options, recordType.getFields());
        }

        # Default: paginated list of all invoices
        hash<auto> vars = {"businessId": search_options.businessId};
        *int fetch_limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        int pageSize = (fetch_limit && fetch_limit < DefaultPageSize) ? fetch_limit : DefaultPageSize;

        return new DefaultRecordIterator<hash<auto>>(
            new WaveRecordIterator(rest, ListInvoicesQuery, "business", "invoices",
                vars, pageSize, recordType.getFields()),
            where_cond, search_options, recordType.getFields());
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace WaveDataProvider
