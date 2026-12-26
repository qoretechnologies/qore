# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file FreshBooksDeleteServiceDataProvider.qc FreshBooks delete service action data provider

/*  FreshBooksDeleteServiceDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FreshBooksDataProvider module
public namespace FreshBooksDataProvider {

#! FreshBooks delete service action data provider
public class FreshBooksDeleteServiceDataProvider inherits FreshBooksDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "delete-service",
            "desc": "Delete a service in FreshBooks",
            "type": "FreshBooksDeleteServiceDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type - requires service ID
        const RequestType = new HashDataType("FreshBooksDeleteServiceRequest").addQoreFields(
            FreshBooksDataProviderBase::BusinessIdField + {
            "id": {
                "display_name": "Service ID",
                "type": new FreshBooksRecordIdDataType(),
                "desc": "The ID of the service to delete",
                "required": True,
            },
        });
    }

    #! Creates the object with a REST client
    constructor(FreshBooksRestClient::FreshBooksRestClientIo rest) : FreshBooksDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "delete-service";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Delete a service in FreshBooks";
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *AbstractDataProviderType getResponseTypeImpl() {
        return new FreshBooksServiceDataType();
    }

    #! Makes a request and returns the response
    /** Performs a DELETE request to remove the service
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string business_id = getPathId("business_id", getBusinessIdFromReq(\req));
        if (req.id <= 0) {
            throw "FRESHBOOKS-ERROR", "id is required for delete operation; an ID is greater than 0";
        }
        doDelete(commentsPath(sprintf("/service/%d", req.id), business_id));
        return {"id": req.id, "vis_state": 1};
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace FreshBooksDataProvider
