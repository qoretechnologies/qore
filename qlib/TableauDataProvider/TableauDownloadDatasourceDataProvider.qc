# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file TableauDownloadDatasourceDataProvider.qc Tableau download datasource action data provider

/*  TableauDownloadDatasourceDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the TableauDataProvider module
public namespace TableauDataProvider {

#! Request type for downloading a datasource
public class TableauDownloadDatasourceRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "datasource_id": {
                "type": StringType,
                "display_name": "Datasource ID",
                "short_desc": "The datasource to download",
                "desc": "The unique identifier of the datasource to download",
                "required": True,
                "example_value": "a1b2c3d4-e5f6-7890-abcd-ef1234567890",
                "ref_data": "datasources",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! The file name is untrusted metadata supplied by the server, never a local path
public class TableauDownloadDatasourceResponseDataType inherits HashDataType {
    constructor() {
        addQoreFields({
            "data": {
                "type": BinaryType,
                "display_name": "File data",
                "short_desc": "Binary datasource content",
                "desc": "The downloaded Tableau datasource file, up to 64 MiB",
                "required": True,
            },
            "filename": {
                "type": StringOrNothingType,
                "display_name": "File name",
                "short_desc": "Name supplied by Tableau",
                "desc": "Untrusted file name from Content-Disposition, not a local path",
            },
            "content_type": {
                "type": StringOrNothingType,
                "display_name": "Content type",
                "short_desc": "Response media type",
                "desc": "The Content-Type sent by Tableau",
            },
        });
    }
}

#! Tableau download datasource action data provider
public class TableauDownloadDatasourceDataProvider inherits TableauDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "download",
            "desc": "Download a datasource from Tableau",
            "type": "TableauDownloadDatasourceDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        const ConstructorOptions = BaseConstructorOptions;

        #! Response type for action registration
        static TableauDownloadDatasourceResponseDataType ResponseType();
    }

    constructor(TableauRestClient::TableauRestClientIo rest) : TableauDataProviderBase(rest) {
    }

    string getName() {
        return "download";
    }

    *string getDesc() {
        return "Download a datasource from Tableau";
    }

    private *AbstractDataProviderType getRequestTypeImpl() {
        return new TableauDownloadDatasourceRequestDataType();
    }

    private *AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        if (!trim(req.datasource_id).val() || req.datasource_id == "." || req.datasource_id == "..") {
            throw "INVALID-REQUEST", "Specify a datasource ID";
        }
        hash<auto> response = doRestRequest("GET", "datasources/" + encode_url(req.datasource_id, True)
            + "/content", NOTHING, True);
        # Raw mode also returns bytes for a login page or an error document sent with HTTP 200.
        string content_type = response.headers."content-type" ?? "";
        if (response.status_code != 200 || response.body.typeCode() != NT_BINARY
                || content_type =~ /^\s*(?:text\/html|application\/(?:[^;\s]+\+)?json)\s*(?:;|$)/i) {
            throw "TABLEAU-API-ERROR", "Expected a binary datasource download";
        }
        hash<auto> result = {} + {"data": response.body};
        if (content_type) {
            result.content_type = content_type;
        }
        string disposition = response.headers."content-disposition" ?? "";
        *string filename = (disposition =~ x/(?:^|;)\s*filename\s*=\s*"([^"]+)"/i)[0]
            ?? (disposition =~ x/(?:^|;)\s*filename\s*=\s*([^";\s]+)/i)[0];
        if (filename) {
            result.filename = filename;
        }
        return result;
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace TableauDataProvider
