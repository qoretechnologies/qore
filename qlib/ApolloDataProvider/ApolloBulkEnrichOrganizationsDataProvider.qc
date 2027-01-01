# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ApolloBulkEnrichOrganizationsDataProvider.qc Apollo bulk enrich organizations action data provider

/*  ApolloBulkEnrichOrganizationsDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ApolloDataProvider module
public namespace ApolloDataProvider {

#! Request type for bulk enriching organizations
public class ApolloBulkEnrichOrganizationsRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "domains": {
                "type": new ListDataType("DomainList", StringType, True),
                "display_name": "Domains",
                "short_desc": "List of organization domains",
                "desc": "One to ten domains to enrich. Supply domains or details.",
            },
            "details": {
                "type": new ListDataType("OrganizationDetails", AutoHashType, True),
                "display_name": "Organization details",
                "short_desc": "One to ten organizations to enrich",
                "desc": "Use domain, linkedin_url, name, or website. Details take precedence over domains.",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Apollo bulk enrich organizations action data provider
public class ApolloBulkEnrichOrganizationsDataProvider inherits ApolloDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "bulk-organizations",
            "desc": "Bulk enrich organizations using Apollo",
            "type": "ApolloBulkEnrichOrganizationsDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        const ConstructorOptions = BaseConstructorOptions;

        static *AbstractDataProviderType RequestType = new ApolloBulkEnrichOrganizationsRequestDataType();
    }

    constructor(ApolloRestClient::ApolloRestClientIo rest) : ApolloDataProviderBase(rest) {
    }

    string getName() {
        return "bulk-organizations";
    }

    *string getDesc() {
        return "Bulk enrich organizations using Apollo";
    }

    private *AbstractDataProviderType getRequestTypeImpl() {
        return new ApolloBulkEnrichOrganizationsRequestDataType();
    }

    private *AbstractDataProviderType getResponseTypeImpl() {
        return AbstractDataProviderTypeMap."list";
    }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        auto entries = req.details ?? req.domains;
        if (!entries || entries.size() > 10) {
            throw "INVALID-REQUEST", "Supply one to ten organization details or domains";
        }
        hash<auto> result;
        if (exists req.details) {
            foreach hash<auto> entry in (req.details) {
                foreach auto pair in (entry.pairIterator()) {
                    if (!inlist(pair.key, ("domain", "linkedin_url", "name", "website"))
                            || pair.value.typeCode() != NT_STRING || !trim(string(pair.value))) {
                        throw "INVALID-REQUEST", "Invalid organization detail";
                    }
                }
                if (!entry) {
                    throw "INVALID-REQUEST", "Each organization needs a domain, linkedin_url, name, or website";
                }
            }
            result = doPost("organizations/bulk_enrich", {"details": req.details});
        } else {
            foreach string domain in (req.domains) {
                if (!trim(domain)) {
                    throw "INVALID-REQUEST", "Empty organization domain";
                }
            }
            result = doPostQuery("organizations/bulk_enrich", {"domains": req.domains});
        }
        return result.organizations ?? result;
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ApolloDataProvider
