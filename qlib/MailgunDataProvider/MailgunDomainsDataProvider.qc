# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MailgunDataProvider module definition

/*  MailgunDomainsDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the MailgunDataProvider module
public namespace MailgunDataProvider {

#! Mailgun domains collection data provider
public class MailgunDomainsDataProvider inherits MailgunDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "domains",
            "desc": "Mailgun domains data provider",
            "type": "MailgunDomainsDataProvider",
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
            "state": <DataProviderOptionInfo>{
                "display_name": "State",
                "short_desc": "Filter by domain state",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter domains by state (`active`, `unverified`, `disabled`)",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "active",
                        "desc": "Active domains",
                    },
                    <AllowedValueInfo>{
                        "value": "unverified",
                        "desc": "Unverified domains",
                    },
                    <AllowedValueInfo>{
                        "value": "disabled",
                        "desc": "Disabled domains",
                    },
                ),
            },
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum number of results",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "Maximum number of domains to return (max 1000)",
            },
        };
    }

    private {
        #! Record type
        static MailgunDomainDataType recordType();
    }

    #! Creates the object with a REST client
    constructor(MailgunRestClient::MailgunRestClientIo rest, *string api_domain)
            : MailgunDataProviderBase(rest, api_domain) {
    }

    #! Creates the object with a connection
    constructor(MailgunRestClient::MailgunRestConnection conn) : MailgunDataProviderBase(conn) {
    }

    #! Returns the provider name
    string getName() {
        return "domains";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Mailgun domains data provider";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Searches for domains
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit && search_options.limit == 0) {
            return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(()), where_cond, search_options);
        }
        hash<auto> params;

        # Build query parameters from search options
        if (search_options.state) {
            params.state = search_options.state;
        }
        params.limit = AbstractDataProvider::getFetchLimit(where_cond, search_options) ?? DefaultPageSize;

        @debug(log(LoggerLevel::DEBUG, "searchRecordsImpl: params=%y", http_mask_value(params)));

        hash<auto> response = doGet(ApiV3 + "/domains", params);
        list<hash<auto>> records = response.items ?? ();

        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond, search_options,
            recordType.getFields());
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace MailgunDataProvider
