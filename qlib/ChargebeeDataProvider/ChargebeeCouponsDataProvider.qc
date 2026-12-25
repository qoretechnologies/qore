# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ChargebeeDataProvider module definition

/*  ChargebeeCouponsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ChargebeeDataProvider module
public namespace ChargebeeDataProvider {

#! Chargebee coupons collection data provider
public class ChargebeeCouponsDataProvider inherits ChargebeeDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "coupons",
            "desc": "Chargebee coupons data provider; list and search coupons",
            "type": "ChargebeeCouponsDataProvider",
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
            "id": <DataProviderOptionInfo>{
                "display_name": "Coupon ID",
                "short_desc": "Get a specific coupon by ID",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter by coupon ID for single record lookup",
            },
            "name": <DataProviderOptionInfo>{
                "display_name": "Name",
                "short_desc": "Filter by coupon name",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter coupons by exact name (name[is])",
            },
            "discount_type": <DataProviderOptionInfo>{
                "display_name": "Discount type",
                "short_desc": "Filter by discount type",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter coupons by discount type (discount_type[is])",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "fixed_amount", "desc": "Fixed amount discount"},
                    <AllowedValueInfo>{"value": "percentage", "desc": "Percentage discount"},
                    <AllowedValueInfo>{"value": "offer_quantity", "desc": "Offer quantity discount"},
                ),
            },
            "duration_type": <DataProviderOptionInfo>{
                "display_name": "Duration type",
                "short_desc": "Filter by duration type",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter coupons by duration type (duration_type[is])",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "one_time", "desc": "One-time coupon"},
                    <AllowedValueInfo>{"value": "forever", "desc": "Forever coupon"},
                    <AllowedValueInfo>{"value": "limited_period", "desc": "Limited period coupon"},
                ),
            },
            "status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by coupon status",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter coupons by status (status[is])",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "active", "desc": "Active coupon"},
                    <AllowedValueInfo>{"value": "expired", "desc": "Expired coupon"},
                    <AllowedValueInfo>{"value": "archived", "desc": "Archived coupon"},
                    <AllowedValueInfo>{"value": "deleted", "desc": "Deleted coupon"},
                    <AllowedValueInfo>{"value": "future", "desc": "Future coupon"},
                ),
            },
            "created_at_from": <DataProviderOptionInfo>{
                "display_name": "Created at from",
                "short_desc": "Filter by creation date (after)",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Filter coupons created at or after this Unix timestamp (created_at[after])",
            },
            "created_at_to": <DataProviderOptionInfo>{
                "display_name": "Created at to",
                "short_desc": "Filter by creation date (before)",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Filter coupons created at or before this Unix timestamp (created_at[before])",
            },
            "updated_at_from": <DataProviderOptionInfo>{
                "display_name": "Updated at from",
                "short_desc": "Filter by update date (after)",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Filter coupons updated at or after this Unix timestamp (updated_at[after])",
            },
            "updated_at_to": <DataProviderOptionInfo>{
                "display_name": "Updated at to",
                "short_desc": "Filter by update date (before)",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Filter coupons updated at or before this Unix timestamp (updated_at[before])",
            },
            "sort_by": <DataProviderOptionInfo>{
                "display_name": "Sort by",
                "short_desc": "Sort field and direction",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Sort results by field and direction (e.g., sort_by[asc] or sort_by[desc])",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "created_at[asc]", "desc": "Sort by creation date ascending"},
                    <AllowedValueInfo>{"value": "created_at[desc]", "desc": "Sort by creation date descending"},
                    <AllowedValueInfo>{"value": "updated_at[asc]", "desc": "Sort by update date ascending"},
                    <AllowedValueInfo>{"value": "updated_at[desc]", "desc": "Sort by update date descending"},
                ),
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum results per page",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Maximum number of results to return (1-100, default 100)",
            },
            "offset": <DataProviderOptionInfo>{
                "display_name": "Offset",
                "short_desc": "Pagination cursor",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Cursor string from previous response's next_offset for pagination",
            },
        };
    }

    private {
        #! Record type
        static ChargebeeCouponDataType recordType();
    }

    #! Creates the object with a REST client
    constructor(ChargebeeRestClient::ChargebeeRestClientIo rest)
            : ChargebeeDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "coupons";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Chargebee coupons data provider; list and search coupons";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Searches for coupons
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        # If id provided, get single record
        if (search_options.id) {
            hash<auto> response = doGet("/coupons/" + search_options.id);
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((response.coupon,)),
                where_cond, search_options, recordType.getFields());
        }

        # Build query parameters from search options with Chargebee filter notation
        hash<auto> params;
        if (search_options.name) {
            params."name[is]" = search_options.name;
        }
        if (search_options.discount_type) {
            params."discount_type[is]" = search_options.discount_type;
        }
        if (search_options.duration_type) {
            params."duration_type[is]" = search_options.duration_type;
        }
        if (search_options.status) {
            params."status[is]" = search_options.status;
        }
        if (search_options.created_at_from) {
            params."created_at[after]" = search_options.created_at_from;
        }
        if (search_options.created_at_to) {
            params."created_at[before]" = search_options.created_at_to;
        }
        if (search_options.updated_at_from) {
            params."updated_at[after]" = search_options.updated_at_from;
        }
        if (search_options.updated_at_to) {
            params."updated_at[before]" = search_options.updated_at_to;
        }
        if (search_options.sort_by) {
            params.sort_by = search_options.sort_by;
        }
        *int fetch_limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        if (fetch_limit) {
            params.limit = fetch_limit;
        }
        if (search_options.offset.typeCode() == NT_STRING && search_options.offset.val()) {
            params.offset = search_options.offset;
        }

        *int target = AbstractDataProvider::getTargetRecordCount(search_options);
        list<hash<auto>> records = ();
        int matched = 0;
        hash<string, bool> seen_tokens = params.offset.val() ? {params.offset: True} : {};
        int page_count = 0;
        while (True) {
            ++page_count;
            hash<auto> response = doGet("/coupons", params);
            list<hash<auto>> page = map $1.coupon, response.list, $1.coupon;
            if (page) {
                records += page;
                if (target > 0) {
                    matched += AbstractDataProvider::countMatchingRecords(page, where_cond, recordType.getFields());
                    if (matched >= target) {
                        break;
                    }
                }
            }
            if (!response.next_offset.val()) {
                break;
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, response.next_offset, page_count);
            params.offset = response.next_offset;
        }

        *hash<auto> local_opts = search_options && search_options.offset.typeCode() == NT_STRING
            ? (search_options - "offset")
            : search_options;
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond, local_opts,
            recordType.getFields());
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ChargebeeDataProvider
