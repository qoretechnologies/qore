# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SquareRefundsDataProvider.qc Square refunds collection data provider

/*  SquareRefundsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SquareDataProvider module
public namespace SquareDataProvider {

#! Square refunds collection data provider
public class SquareRefundsDataProvider inherits SquareDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "refunds",
            "desc": "Square refunds data provider for listing refunds",
            "type": "SquareRefundsDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "constructor_options": ConstructorOptions,
            "search_options": GenericRecordSearchOptions + SearchOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "refund_id": <DataProviderOptionInfo>{
                "display_name": "Refund ID",
                "short_desc": "Get a specific refund by ID",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter by refund ID for single record lookup",
            },
            "begin_time": <DataProviderOptionInfo>{
                "display_name": "Begin time",
                "short_desc": "Filter by start time",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Return refunds created at or after this timestamp",
            },
            "end_time": <DataProviderOptionInfo>{
                "display_name": "End time",
                "short_desc": "Filter by end time",
                "type": AbstractDataProviderType::get(SoftDateOrNothingType),
                "desc": "Return refunds created before this timestamp",
            },
            "sort_order": <DataProviderOptionInfo>{
                "display_name": "Sort order",
                "short_desc": "Sort direction",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Sort direction (ASC, DESC)",
            },
            "location_id": <DataProviderOptionInfo>{
                "display_name": "Location ID",
                "short_desc": "Filter by location",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter refunds by location ID",
            },
            "status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by refund status",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter refunds by status (PENDING, COMPLETED, REJECTED, FAILED)",
            },
            "source_type": <DataProviderOptionInfo>{
                "display_name": "Source type",
                "short_desc": "Filter by source type",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter refunds by source type (CARD, BANK_ACCOUNT)",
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
    constructor(SquareRestClient::SquareRestClientIo rest) : SquareDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "refunds";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Square refunds data provider for listing refunds";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        # the fields of the record type (issue #5838: AbstractDataProvider calls this method for them)
        return (new SquareRefundDataType()).getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        # If refund_id provided, get single record
        if (search_options.refund_id) {
            hash<auto> result = doGet("refunds/" + search_options.refund_id);
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((result.refund,)),
                where_cond, search_options);
        }

        # Build query params
        hash<auto> params;
        if (search_options.begin_time) {
            params.begin_time = formatDateTimeSquare(search_options.begin_time);
        }
        if (search_options.end_time) {
            params.end_time = formatDateTimeSquare(search_options.end_time);
        }
        if (search_options.sort_order) {
            params.sort_order = search_options.sort_order;
        }
        if (search_options.location_id) {
            params.location_id = search_options.location_id;
        }
        if (search_options.status) {
            params.status = search_options.status;
        }
        if (search_options.source_type) {
            params.source_type = search_options.source_type;
        }

        list<hash<auto>> all_records = fetchAllPages("refunds", "refunds", params,
            AbstractDataProvider::getFetchLimit(where_cond, search_options), where_cond, search_options);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(all_records), where_cond,
            search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace SquareDataProvider
