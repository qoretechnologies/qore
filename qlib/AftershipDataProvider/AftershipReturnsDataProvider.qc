# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AftershipDataProvider module definition

/** AftershipReturnsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the AftershipDataProvider module
public namespace AftershipDataProvider {
#! Search options for listing returns
public const AftershipReturnsSearchOptions = {
    "approval_status": <DataProviderOptionInfo>{
        "display_name": "Approval status",
        "short_desc": "Filter by approval status",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Filter returns by approval status",
        "preselected": True,
        "allowed_values": (
            <AllowedValueInfo>{"value": "submitted", "display_name": "Submitted"},
            <AllowedValueInfo>{"value": "approved", "display_name": "Approved"},
            <AllowedValueInfo>{"value": "done", "display_name": "Done"},
            <AllowedValueInfo>{"value": "rejected", "display_name": "Rejected"},
            <AllowedValueInfo>{"value": "expired", "display_name": "Expired"},
        ),
    },
    "customer_email": <DataProviderOptionInfo>{
        "display_name": "Customer email",
        "short_desc": "Filter by customer email",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Filter returns by customer email address",
    },
    "outcome": <DataProviderOptionInfo>{
        "display_name": "Outcome",
        "short_desc": "Filter by return outcome",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Filter returns by outcome type",
        "allowed_values": (
            <AllowedValueInfo>{"value": "exchange", "display_name": "Exchange"},
            <AllowedValueInfo>{"value": "refund", "display_name": "Refund"},
            <AllowedValueInfo>{"value": "upsell", "display_name": "Upsell"},
            <AllowedValueInfo>{"value": "store_credit", "display_name": "Store credit"},
        ),
    },
    "return_method": <DataProviderOptionInfo>{
        "display_name": "Return method",
        "short_desc": "Filter by return method",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Filter returns by shipping method",
        "allowed_values": (
            <AllowedValueInfo>{"value": "happy_returns", "display_name": "Happy Returns"},
            <AllowedValueInfo>{"value": "retail_reworks", "display_name": "Retail reworks"},
            <AllowedValueInfo>{"value": "retailer_label", "display_name": "Retailer label"},
            <AllowedValueInfo>{"value": "carrier_pickup", "display_name": "Carrier pickup"},
            <AllowedValueInfo>{"value": "customer_courier", "display_name": "Customer courier"},
            <AllowedValueInfo>{"value": "in_store", "display_name": "In store"},
            <AllowedValueInfo>{"value": "green_return", "display_name": "Green return"},
            <AllowedValueInfo>{"value": "carrier_dropoff", "display_name": "Carrier dropoff"},
        ),
    },
    "order_name": <DataProviderOptionInfo>{
        "display_name": "Order name",
        "short_desc": "Filter by order name",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Filter by order name (e.g., `#1001`)",
    },
    "created_at_min": <DataProviderOptionInfo>{
        "display_name": "Created after",
        "short_desc": "Filter by minimum creation date",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "Filter returns created after this date",
    },
    "created_at_max": <DataProviderOptionInfo>{
        "display_name": "Created before",
        "short_desc": "Filter by maximum creation date",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "Filter returns created before this date",
    },
    "page": <DataProviderOptionInfo>{
        "display_name": "Page",
        "short_desc": "Page number",
        "type": AbstractDataProviderTypeMap."*int",
        "desc": "Page number for pagination (1-200, default `1`)",
    },
    "limit": <DataProviderOptionInfo>{
        "display_name": "Limit",
        "short_desc": "Number of results per page",
        "type": AbstractDataProviderTypeMap."*int",
        "desc": "Number of returns per page (1-50, default `10`)",
        "preselected": True,
    },
};

#! Data provider for listing/searching returns (DPAT_FIND)
public class AftershipReturnsDataProvider inherits AftershipDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "returns",
            "type": "AftershipReturnsDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_read": True,
            "has_record": True,
            "supports_native_search": True,
            "search_options": GenericRecordSearchOptions + AftershipReturnsSearchOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    constructor(RestClientIo::RestClientIo rest) : AftershipDataProviderBase(rest) {}
    constructor(*hash<auto> options) : AftershipDataProviderBase(options) {}
    string getName() { return ProviderInfo.name; }

    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListIterator<hash<auto>>(()), where_cond, search_options);
        }
        hash<auto> base_params = {};
        if (search_options.approval_status) base_params.approval_status = search_options.approval_status;
        if (search_options.customer_email) base_params.customer_email = search_options.customer_email;
        if (search_options.outcome) base_params.outcomes = search_options.outcome;
        if (search_options.return_method) base_params.return_method = search_options.return_method;
        if (search_options.order_name) base_params.order_name = search_options.order_name;
        if (search_options.created_at_min) base_params.created_at_min = search_options.created_at_min;
        if (search_options.created_at_max) base_params.created_at_max = search_options.created_at_max;

        *int target = AbstractDataProvider::getTargetRecordCount(search_options);
        *int fetch_limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        int max_page_size = 50;
        int page_size = (fetch_limit && fetch_limit < max_page_size) ? fetch_limit : max_page_size;
        int page = search_options.page ? int(search_options.page) : 1;
        list<hash<auto>> recs = ();
        int matched = 0;
        hash<string, bool> seen_tokens = {};
        int page_num = 0;

        while (True) {
            hash<auto!> params = base_params + {"page": page, "limit": page_size};
            string path = "returns?" + (
                map sprintf("%s=%s", encode_url($1.key, True), encode_url(string($1.value), True)),
                    params.pairIterator()
            ).join("&");
            hash<auto> response = doReturnsCommand("GET", path);
            list<hash<auto>> page_recs = response.body.data.returns ?? ();
            if (page_recs) {
                recs += page_recs;
                if (exists target) {
                    matched += AbstractDataProvider::countMatchingRecords(page_recs, where_cond);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            *hash<auto> pag = response.body.data.pagination;
            if (exists pag.has_next_page) {
                if (!pag.has_next_page) {
                    break;
                }
            } else if (exists pag.total) {
                int total = int(pag.total);
                if (recs.size() >= total) {
                    break;
                }
                if (exists pag.limit && int(pag.limit) > 0 && page * int(pag.limit) >= total) {
                    break;
                }
            } else if (!page_recs || page_recs.size() < page_size) {
                break;
            }
            ++page;
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, string(page), ++page_num);
        }
        return new DefaultRecordIterator<hash<auto>>(new ListIterator<hash<auto>>(recs), where_cond, search_options);
    }

    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return AftershipReturnDataType.getFields();
    }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}
}
