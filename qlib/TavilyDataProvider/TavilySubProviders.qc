# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Tavily sub-provider class definitions

/** TavilySubProviders.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace TavilyDataProvider {
public class TavilySearchDataProvider inherits TavilyDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "search",
            "type": "TavilySearchDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        const TavilySearchRequestDataType RequestType = new TavilySearchRequestDataType();
        const TavilySearchResponseDataType ResponseType = new TavilySearchResponseDataType();
    }

    constructor(RestClientIo::RestClientIo rest) : TavilyDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : TavilyDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doRestCommand("POST", "search", req).body;
    }
}

public class TavilyExtractDataProvider inherits TavilyDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "extract",
            "type": "TavilyExtractDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        const TavilyExtractRequestDataType RequestType = new TavilyExtractRequestDataType();
        const TavilyExtractResponseDataType ResponseType = new TavilyExtractResponseDataType();
    }

    constructor(RestClientIo::RestClientIo rest) : TavilyDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : TavilyDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doRestCommand("POST", "extract", req).body;
    }
}

public class TavilyCrawlDataProvider inherits TavilyDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "crawl",
            "type": "TavilyCrawlDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        const TavilyCrawlRequestDataType RequestType = new TavilyCrawlRequestDataType();
        const TavilyCrawlResponseDataType ResponseType = new TavilyCrawlResponseDataType();
    }

    constructor(RestClientIo::RestClientIo rest) : TavilyDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : TavilyDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doRestCommand("POST", "crawl", req).body;
    }
}

public class TavilyMapDataProvider inherits TavilyDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "map",
            "type": "TavilyMapDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        const TavilyMapRequestDataType RequestType = new TavilyMapRequestDataType();
        const TavilyMapResponseDataType ResponseType = new TavilyMapResponseDataType();
    }

    constructor(RestClientIo::RestClientIo rest) : TavilyDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : TavilyDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doRestCommand("POST", "map", req).body;
    }
}

#! Starts a research task
public class TavilyResearchDataProvider inherits TavilyDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "research",
            "type": "TavilyResearchDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        const TavilyResearchRequestDataType RequestType = new TavilyResearchRequestDataType();
        const TavilyResearchTaskDataType ResponseType = new TavilyResearchTaskDataType();
    }

    constructor(RestClientIo::RestClientIo rest) : TavilyDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : TavilyDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doRestCommand("POST", "research", req).body;
    }
}

#! Reads a research task and, once it has finished, its report
public class TavilyGetResearchDataProvider inherits TavilyDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "get-research",
            "type": "TavilyGetResearchDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        const TavilyGetResearchRequestDataType RequestType = new TavilyGetResearchRequestDataType();
        const TavilyResearchReportDataType ResponseType = new TavilyResearchReportDataType();
    }

    constructor(RestClientIo::RestClientIo rest) : TavilyDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : TavilyDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        # a task that has not finished answers 202 with only its status, which is not an error;
        # the caller reads "status" and asks again
        return doRestCommand("GET", "research/" + encode_url(req.request_id, True)).body;
    }
}

#! Reports what the API key and the account have spent
public class TavilyUsageDataProvider inherits TavilyDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "usage",
            "type": "TavilyUsageDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        const TavilyUsageRequestDataType RequestType = new TavilyUsageRequestDataType();
        const TavilyUsageResponseDataType ResponseType = new TavilyUsageResponseDataType();
    }

    constructor(RestClientIo::RestClientIo rest) : TavilyDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : TavilyDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        # the project is named in a header rather than in the query string
        *hash<auto> hdr = req.project_id.val() ? {"X-Project-ID": req.project_id} : NOTHING;
        return doRestCommand("GET", "usage", NOTHING, hdr).body;
    }
}

#! Lists the requests made against the account
public class TavilyLogsDataProvider inherits TavilyDataProviderCommon {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "logs",
            "type": "TavilyLogsDataProvider",
            "constructor_options": ConstructorOptions,
            "supports_request": True,
        };
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
        const TavilyLogsRequestDataType RequestType = new TavilyLogsRequestDataType();
        const TavilyLogsResponseDataType ResponseType = new TavilyLogsResponseDataType();
    }

    constructor(RestClientIo::RestClientIo rest) : TavilyDataProviderCommon(rest) {}
    constructor(*hash<auto> options) : TavilyDataProviderCommon(options) {}

    string getName() { return ProviderInfo.name; }
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() { return RequestType; }
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() { return ResponseType; }
    private hash<DataProviderInfo> getStaticInfoImpl() { return ProviderInfo; }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doRestCommand("POST", "logs", req).body;
    }
}
}
