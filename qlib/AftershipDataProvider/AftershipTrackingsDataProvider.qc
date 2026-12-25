# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AftershipDataProvider module definition

/** AftershipTrackingsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Search options for listing trackings
public const AftershipTrackingsSearchOptions = {
    "keyword": <DataProviderOptionInfo>{
        "display_name": "Keyword",
        "short_desc": "Search keyword",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Search keyword to filter trackings by tracking number, title, order ID, etc.",
        "preselected": True,
    },
    "slug": <DataProviderOptionInfo>{
        "display_name": "Courier code",
        "short_desc": "Filter by courier code",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Filter trackings by courier code (e.g., `fedex`, `ups`)",
    },
    "tag": <DataProviderOptionInfo>{
        "display_name": "Status tag",
        "short_desc": "Filter by status tag",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Filter trackings by delivery status tag",
        "preselected": True,
        "allowed_values": (
            <AllowedValueInfo>{"value": "Pending", "display_name": "Pending"},
            <AllowedValueInfo>{"value": "InfoReceived", "display_name": "Info received"},
            <AllowedValueInfo>{"value": "InTransit", "display_name": "In transit"},
            <AllowedValueInfo>{"value": "OutForDelivery", "display_name": "Out for delivery"},
            <AllowedValueInfo>{"value": "AttemptFail", "display_name": "Attempt failed"},
            <AllowedValueInfo>{"value": "Delivered", "display_name": "Delivered"},
            <AllowedValueInfo>{"value": "AvailableForPickup", "display_name": "Available for pickup"},
            <AllowedValueInfo>{"value": "Exception", "display_name": "Exception"},
            <AllowedValueInfo>{"value": "Expired", "display_name": "Expired"},
        ),
    },
    "created_at_min": <DataProviderOptionInfo>{
        "display_name": "Created after",
        "short_desc": "Filter by minimum creation date",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "Filter trackings created after this date",
    },
    "created_at_max": <DataProviderOptionInfo>{
        "display_name": "Created before",
        "short_desc": "Filter by maximum creation date",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "Filter trackings created before this date",
    },
    "updated_at_min": <DataProviderOptionInfo>{
        "display_name": "Updated after",
        "short_desc": "Filter by minimum update date",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "Filter trackings updated after this date",
    },
    "updated_at_max": <DataProviderOptionInfo>{
        "display_name": "Updated before",
        "short_desc": "Filter by maximum update date",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "Filter trackings updated before this date",
    },
    "tracking_numbers": <DataProviderOptionInfo>{
        "display_name": "Tracking numbers",
        "short_desc": "Filter by tracking numbers",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Comma-separated tracking numbers to filter by (up to 50)",
    },
    "order_id": <DataProviderOptionInfo>{
        "display_name": "Order ID",
        "short_desc": "Filter by order ID",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Filter trackings by the order ID",
        "preselected": True,
    },
    "shipment_tags": <DataProviderOptionInfo>{
        "display_name": "Shipment tags",
        "short_desc": "Filter by shipment tags",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Comma-separated shipment tags to filter by",
    },
    "return_to_sender": <DataProviderOptionInfo>{
        "display_name": "Return to sender",
        "short_desc": "Filter return-to-sender shipments",
        "type": AbstractDataProviderTypeMap."*bool",
        "desc": "Filter trackings by return-to-sender status. Set to `True` to show only "
            "return-to-sender shipments, `False` to exclude them",
    },
    "origin": <DataProviderOptionInfo>{
        "display_name": "Origin country",
        "short_desc": "Filter by origin country",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "ISO Alpha-3 origin country code(s), comma-separated",
    },
    "destination": <DataProviderOptionInfo>{
        "display_name": "Destination country",
        "short_desc": "Filter by destination country",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "ISO Alpha-3 destination country code(s), comma-separated",
    },
    "cursor": <DataProviderOptionInfo>{
        "display_name": "Cursor",
        "short_desc": "Pagination cursor",
        "type": AbstractDataProviderTypeMap."*string",
        "desc": "Cursor for pagination; use the value from the previous response to get the next page",
    },
    "limit": <DataProviderOptionInfo>{
        "display_name": "Limit",
        "short_desc": "Number of results per page",
        "type": AbstractDataProviderTypeMap."*int",
        "desc": "Number of trackings per page (max 200)",
        "preselected": True,
    },
};

#! Data provider for listing/searching trackings (DPAT_FIND)
public class AftershipTrackingsDataProvider inherits AftershipDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "trackings",
            "type": "AftershipTrackingsDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_read": True,
            "has_record": True,
            "supports_native_search": True,
            "search_options": GenericRecordSearchOptions + AftershipTrackingsSearchOptions,
        };

        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    constructor(RestClientIo::RestClientIo rest) : AftershipDataProviderBase(rest) {}
    constructor(*hash<auto> options) : AftershipDataProviderBase(options) {}
    string getName() { return ProviderInfo.name; }

    #! Returns the record type
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListIterator<hash<auto>>(()), where_cond, search_options);
        }
        hash<auto> base_params = {};
        if (search_options.keyword) base_params.keyword = search_options.keyword;
        if (search_options.slug) base_params.slug = search_options.slug;
        if (search_options.tag) base_params.tag = search_options.tag;
        if (search_options.created_at_min) base_params.created_at_min = search_options.created_at_min;
        if (search_options.created_at_max) base_params.created_at_max = search_options.created_at_max;
        if (search_options.updated_at_min) base_params.updated_at_min = search_options.updated_at_min;
        if (search_options.updated_at_max) base_params.updated_at_max = search_options.updated_at_max;
        if (search_options.tracking_numbers) base_params.tracking_numbers = search_options.tracking_numbers;
        if (search_options.order_id) base_params.order_id = search_options.order_id;
        if (search_options.shipment_tags) base_params.shipment_tags = search_options.shipment_tags;
        if (exists search_options.return_to_sender) base_params.return_to_sender = search_options.return_to_sender;
        if (search_options.origin) base_params.origin = search_options.origin;
        if (search_options.destination) base_params.destination = search_options.destination;

        *int target = AbstractDataProvider::getTargetRecordCount(search_options);
        *int fetch_limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        int max_page_size = 200;
        int page_size = (fetch_limit && fetch_limit < max_page_size) ? fetch_limit : max_page_size;
        *string cursor = search_options.cursor;
        list<hash<auto>> trackings = ();
        int matched = 0;
        hash<string, bool> seen_tokens = {};
        if (cursor.val()) {
            seen_tokens{cursor} = True;
        }
        int page_num = 0;

        while (True) {
            hash<auto!> params = base_params + {"limit": page_size};
            if (cursor.val()) {
                params.cursor = cursor;
            }
            string path = "trackings?" + (
                map sprintf("%s=%s", encode_url($1.key, True), encode_url(string($1.value), True)),
                    params.pairIterator()
            ).join("&");
            hash<auto> response = doTrackingCommand("GET", path);
            list<hash<auto>> page_recs = response.body.data.trackings ?? ();
            if (page_recs) {
                trackings += page_recs;
                if (exists target) {
                    matched += AbstractDataProvider::countMatchingRecords(page_recs, where_cond);
                    if (matched >= target) {
                        break;
                    }
                }
            }
            *hash<auto> pag = response.body.data.pagination;
            *string next_cursor = pag.next_cursor;
            if (pag.has_next_page) {
                if (!next_cursor.val()) {
                    throw "PAGINATION-ERROR", "Aftership trackings API returned has_next_page=True without next_cursor";
                }
            } else if (!next_cursor.val()) {
                break;
            }
            AbstractDataProvider::checkPaginationProgress(\seen_tokens, next_cursor, ++page_num);
            cursor = next_cursor;
        }
        return new DefaultRecordIterator<hash<auto>>(new ListIterator<hash<auto>>(trackings), where_cond, search_options);
    }

    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return AftershipTrackingDataType.getFields();
    }

    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }
}
}
