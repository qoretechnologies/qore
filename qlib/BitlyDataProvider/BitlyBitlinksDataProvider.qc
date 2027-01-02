# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file BitlyBitlinksDataProvider.qc Bitly bitlinks collection data provider

/*  BitlyBitlinksDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the BitlyDataProvider module
public namespace BitlyDataProvider {

#! Bitly bitlinks collection data provider
public class BitlyBitlinksDataProvider inherits BitlyDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "bitlinks",
            "desc": "Bitly bitlinks data provider for listing and searching shortened links",
            "type": "BitlyBitlinksDataProvider",
            "has_record": True,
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
            "bitlink": <DataProviderOptionInfo>{
                "display_name": "Bitlink",
                "short_desc": "Get a specific bitlink by ID",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "The bitlink ID to retrieve (e.g., `bit.ly/abc123`). "
                    "When provided, returns a single record",
            },
            "group_guid": <DataProviderOptionInfo>{
                "display_name": "Group GUID",
                "short_desc": "Filter by group (required for listing)",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "The group GUID to list bitlinks for. Required when listing "
                    "bitlinks (not needed when retrieving a single bitlink by ID)",
                "ref_data": "groups",
            },
            "keyword": <DataProviderOptionInfo>{
                "display_name": "Keyword",
                "short_desc": "Search by keyword",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Search bitlinks by hostname and path (case-insensitive)",
            },
            "created_after": <DataProviderOptionInfo>{
                "display_name": "Created after",
                "short_desc": "Filter by creation date (after)",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter bitlinks created after this Unix epoch timestamp (seconds) or ISO 8601 timestamp "
                    "(converted to Unix epoch seconds)",
            },
            "created_before": <DataProviderOptionInfo>{
                "display_name": "Created before",
                "short_desc": "Filter by creation date (before)",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter bitlinks created before this Unix epoch timestamp (seconds) or ISO 8601 timestamp "
                    "(converted to Unix epoch seconds)",
            },
            "modified_after": <DataProviderOptionInfo>{
                "display_name": "Modified after",
                "short_desc": "Filter by modification date",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter bitlinks modified after this Unix epoch timestamp (seconds) or ISO 8601 timestamp "
                    "(converted to Unix epoch seconds)",
            },
            "archived": <DataProviderOptionInfo>{
                "display_name": "Archived",
                "short_desc": "Filter by archive status",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter by whether bitlinks are archived",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "on", "display_name": "Archived"},
                    <AllowedValueInfo>{"value": "off", "display_name": "Not archived"},
                    <AllowedValueInfo>{"value": "both", "display_name": "Both"},
                ),
            },
            "custom_bitlink": <DataProviderOptionInfo>{
                "display_name": "Custom bitlink",
                "short_desc": "Filter custom back-halves",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter bitlinks that have custom back-halves",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "on", "display_name": "Has custom"},
                    <AllowedValueInfo>{"value": "off", "display_name": "No custom"},
                    <AllowedValueInfo>{"value": "both", "display_name": "Both"},
                ),
            },
            "tags": <DataProviderOptionInfo>{
                "display_name": "Tags",
                "short_desc": "Filter by tags",
                "type": AbstractDataProviderType::get(SoftAutoListOrNothingType),
                "desc": "Filter bitlinks by tags",
            },
            "campaign_guid": <DataProviderOptionInfo>{
                "display_name": "Campaign GUID",
                "short_desc": "Filter by campaign",
                "type": AbstractDataProviderType::get(SoftStringOrNothingType),
                "desc": "Filter bitlinks by campaign GUID",
                "ref_data": "campaigns",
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
            "shorten": Class::forName("BitlyShortenBitlinkDataProvider"),
            "create": Class::forName("BitlyCreateBitlinkDataProvider"),
            "update": Class::forName("BitlyUpdateBitlinkDataProvider"),
            "delete": Class::forName("BitlyDeleteBitlinkDataProvider"),
            "clicks": Class::forName("BitlyBitlinkClicksDataProvider"),
            "create-custom": Class::forName("BitlyCreateCustomBitlinkDataProvider"),
        };
    }

    #! Creates the object with a REST client
    constructor(RestClientIo::RestClientIo rest) : BitlyDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "bitlinks";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Bitly bitlinks data provider for listing and searching shortened links";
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
        return new BitlyBitlinkDataType().getFields();
    }

    #! Returns an iterator for records matching the search criteria
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        # If bitlink ID provided, get single record
        if (search_options.bitlink) {
            hash<auto> result = doGet("bitlinks/" + encodeBitlink(search_options.bitlink));
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator((result,)),
                where_cond, search_options);
        }

        # Build and validate query params before making any HTTP request
        hash<auto> params;
        if (search_options.keyword) {
            params.query = search_options.keyword;
        }
        if (search_options.created_after) {
            params.created_after = formatEpochParam(search_options.created_after, "created_after");
        }
        if (search_options.created_before) {
            params.created_before = formatEpochParam(search_options.created_before, "created_before");
        }
        if (search_options.modified_after) {
            params.modified_after = formatEpochParam(search_options.modified_after, "modified_after");
        }
        if (search_options.archived) {
            params.archived = search_options.archived;
        }
        if (search_options.custom_bitlink) {
            params.custom_bitlink = search_options.custom_bitlink;
        }
        if (search_options.tags) {
            params.tags = search_options.tags;
        }
        if (search_options.campaign_guid) {
            params.campaign_guid = search_options.campaign_guid;
        }

        # group_guid is required for listing
        *string group_guid = search_options.group_guid;
        if (!group_guid) {
            # Auto-detect default group
            hash<auto> groups = doGet("groups");
            if (groups.groups) {
                group_guid = groups.groups[0].guid;
            }
            if (!group_guid) {
                throw "BITLY-ERROR", "group_guid is required to list bitlinks and no default "
                    "group could be detected";
            }
        }

        list<hash<auto>> all_records = fetchAllPages(
            "groups/" + group_guid + "/bitlinks", "links", params, AbstractDataProvider::getFetchLimit(where_cond, search_options), where_cond, search_options);
        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(all_records), where_cond,
            search_options);
    }

    #! Converts a Unix epoch seconds string or ISO 8601 timestamp string to Unix epoch seconds
    private static string formatEpochParam(string val, string field_name) {
        if (val =~ /^[0-9]+$/) {
            return val;
        }
        if (val !~ /^[0-9]{4}-[0-9]{2}-[0-9]{2}(?:[T ][0-9]{2}:[0-9]{2}(?::[0-9]{2}(?:\.[0-9]+)?)?(?:Z|[+-][0-9]{2}:?[0-9]{2})?)?$/) {
            throw "BITLY-INVALID-DATE", sprintf("invalid %s timestamp %y: expected Unix epoch seconds or ISO 8601 "
                "date/time", field_name, val);
        }
        try {
            date d = date(val);
            if (d.relative()) {
                throw "BITLY-INVALID-DATE", sprintf("invalid %s timestamp %y: expected an absolute date/time",
                    field_name, val);
            }
            return string(get_epoch_seconds(d));
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "BITLY-INVALID-DATE") {
                rethrow;
            }
            throw "BITLY-INVALID-DATE", sprintf("invalid %s timestamp %y: %s", field_name, val, ex.desc);
        }
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace BitlyDataProvider
