# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore InstantlyDataProvider module definition

/*  InstantlyLeadLabelsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the InstantlyDataProvider module
public namespace InstantlyDataProvider {

#! Instantly lead labels collection data provider
public class InstantlyLeadLabelsDataProvider inherits InstantlyDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "lead-labels",
            "desc": "Instantly lead labels data provider; list and search lead labels",
            "type": "InstantlyLeadLabelsDataProvider",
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
            "search": <DataProviderOptionInfo>{
                "display_name": "Search",
                "short_desc": "Filter labels by name",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter labels by name (e.g., `Hot Lead`)",
            },
            "interest_status": <DataProviderOptionInfo>{
                "display_name": "Interest status",
                "short_desc": "Filter by interest status",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter by interest status: `positive`, `neutral`, or `negative`",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "positive", "display_name": "Positive"},
                    <AllowedValueInfo>{"value": "neutral", "display_name": "Neutral"},
                    <AllowedValueInfo>{"value": "negative", "display_name": "Negative"},
                ),
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum number of results to return",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "The maximum number of results to return per page (1-100)",
            },
        };
    }

    private {
        #! Record type
        static InstantlyLeadLabelDataType recordType();
    }

    #! Creates the object with a REST client
    constructor(InstantlyRestClient::InstantlyRestClientIo rest)
            : InstantlyDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "lead-labels";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Instantly lead labels data provider; list and search lead labels";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Searches for lead labels
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        hash<auto> params;

        if (search_options.search) {
            params.search = search_options.search;
        }
        if (search_options.interest_status) {
            params.interest_status = search_options.interest_status;
        }
        *int fetch_limit = AbstractDataProvider::getFetchLimit(where_cond, search_options);
        if (fetch_limit) {
            params.limit = fetch_limit;
        }

        list<auto> records = doPaginatedGet("/lead-labels", params, "items", where_cond, search_options);

        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond, search_options,
            recordType.getFields());
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace InstantlyDataProvider
