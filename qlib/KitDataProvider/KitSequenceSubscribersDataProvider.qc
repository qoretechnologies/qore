# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KitSequenceSubscribersDataProvider.qc Kit sequence subscribers collection data provider

/*  KitSequenceSubscribersDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KitDataProvider module
public namespace KitDataProvider {

#! Kit sequence subscribers collection data provider
public class KitSequenceSubscribersDataProvider inherits KitDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "sequence-subscribers",
            "desc": "Kit sequence subscribers data provider for listing subscribers of a sequence",
            "type": "KitSequenceSubscribersDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "constructor_options": ConstructorOptions,
            "search_options": GenericRecordSearchOptions + SearchOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "sequence_id": <DataProviderOptionInfo>{
                "display_name": "Sequence ID",
                "short_desc": "The sequence ID to list subscribers for",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The sequence ID to list subscribers for (required)",
                "required": True,
                "ref_data": "sequences",
            },
            "subscriber_state": <DataProviderOptionInfo>{
                "display_name": "Subscriber state",
                "short_desc": "Filter by subscriber state",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter subscribers by state",
                "allowed_values": (<AllowedValueInfo>{"value": "active"}, <AllowedValueInfo>{"value": "inactive"}),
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
    constructor(KitRestClient::KitRestClientIo rest) : KitDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "sequence-subscribers";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Kit sequence subscribers data provider for listing subscribers of a sequence";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        # the fields of the record type (issue #5838: AbstractDataProvider calls this method for them)
        return (new KitSubscriberDataType()).getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        if (!search_options.sequence_id) {
            throw "SEARCH-OPTION-ERROR", "sequence_id is required for sequence-subscribers "
                "provider";
        }

        # Build query params
        hash<auto> params;
        if (search_options.subscriber_state) {
            params.subscriber_state = search_options.subscriber_state;
        }

        list<hash<auto>> all_records = fetchAllPages(
            sprintf("sequences/%s/subscribers", encode_url(search_options.sequence_id, True)), "subscribers",
            params, AbstractDataProvider::getFetchLimit(where_cond, search_options), where_cond, search_options);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(all_records), where_cond,
            search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace KitDataProvider
