# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ZohoInvoiceDataProvider module definition

/*  ZohoInvoiceMarkProjectDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ZohoInvoiceDataProvider module
public namespace ZohoInvoiceDataProvider {

#! Zoho Invoice mark project data provider - marks a project as active or inactive
public class ZohoInvoiceMarkProjectDataProvider inherits ZohoInvoiceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "mark-project",
            "desc": "Marks a project as active or inactive",
            "type": "ZohoInvoiceMarkProjectDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions + {
            "project_id": <DataProviderOptionInfo>{
                "display_name": "Project ID",
                "short_desc": "The project to mark",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The ID of the project to mark",
                "required": True,
            },
        };

        #! Request type
        const RequestType = new HashDataType("MarkProjectRequest").addQoreFields(
            ZohoInvoiceDataProviderBase::OrganizationIdField + {
            "project_id": {
                "display_name": "Project ID",
                "type": SoftStringType,
                "desc": "The ID of the project to mark",
            },
            "status": {
                "display_name": "Status",
                "type": SoftStringType,
                "desc": "The status to set",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "active", "desc": "Mark as active"},
                    <AllowedValueInfo>{"value": "inactive", "desc": "Mark as inactive"},
                ),
            },
        });

        #! Response type
        const ResponseType = new HashDataType("MarkProjectResponse").addQoreFields({
            "code": {
                "display_name": "Code",
                "type": SoftIntType,
                "desc": "Response code (0 for success)",
            },
            "message": {
                "display_name": "Message",
                "type": SoftStringType,
                "desc": "Response message",
            },
        });
    }

    private {
        #! The project ID
        string project_id;
    }

    #! Creates the object with a REST client
    constructor(ZohoInvoiceRestClient::ZohoInvoiceRestClientIo rest) : ZohoInvoiceDataProviderBase(rest) {
    }

    #! Creates the object with options
    constructor(ZohoInvoiceRestClient::ZohoInvoiceRestClientIo rest, *hash<auto> options) : ZohoInvoiceDataProviderBase(rest) {
        if (options.project_id) {
            project_id = options.project_id;
        }
    }

    #! Returns the provider name
    string getName() {
        return "mark-project";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Marks a project as active or inactive";
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("project_id", req.project_id ?? request_options.project_id ?? project_id, "mark");
        string status = req.status;
        if (!status) {
            throw "ZOHOINVOICE-ERROR", "status is required for mark operation (active, inactive)";
        }

        # Validate status
        if (status !~ /^(active|inactive)$/i) {
            throw "ZOHOINVOICE-ERROR", sprintf("Invalid status '%s'; must be one of: active, inactive", status);
        }

        return doPost(sprintf("/projects/%s/%s", id, status.lwr()), NOTHING, org_id);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ZohoInvoiceDataProvider
