# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KitSequencesDataProvider.qc Kit sequences collection data provider

/*  KitSequencesDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Kit sequences collection data provider
public class KitSequencesDataProvider inherits KitDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "sequences",
            "desc": "Kit sequences data provider for listing sequences",
            "type": "KitSequencesDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "supports_children": True,
            "children_can_support_apis": True,
            "constructor_options": ConstructorOptions,
            "search_options": GenericRecordSearchOptions + SearchOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "sequence_id": <DataProviderOptionInfo>{
                "display_name": "Sequence ID",
                "short_desc": "Filter by sequence ID",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter by sequence ID",
                "ref_data": "sequences",
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum results",
                "type": AbstractDataProviderType::get(SoftIntOrNothingType),
                "desc": "Maximum number of results to return",
            },
        };

        #! Child provider map
        const ChildMap = {
            "add-subscriber": Class::forName("KitAddSubscriberToSequenceDataProvider"),
            "sequence-subscribers": Class::forName("KitSequenceSubscribersDataProvider"),
        };
    }

    #! Creates the object with a REST client
    constructor(KitRestClient::KitRestClientIo rest) : KitDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "sequences";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Kit sequences data provider for listing sequences";
    }

    #! Returns child provider names
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns a child provider by name
    private *AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (cls) {
            return cls.newObject(rest);
        }
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        # the fields of the record type (issue #5838: AbstractDataProvider calls this method for them)
        return (new KitSequenceDataType()).getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        # If sequence_id provided, get single record
        if (search_options.sequence_id) {
            hash<auto> result = doGet("sequences/" + encode_url(search_options.sequence_id, True));
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((result.sequence,)),
                where_cond, search_options);
        }

        list<hash<auto>> all_records = fetchAllPages("sequences", "sequences", NOTHING,
            AbstractDataProvider::getFetchLimit(where_cond, search_options), where_cond, search_options);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(all_records), where_cond,
            search_options);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace KitDataProvider
