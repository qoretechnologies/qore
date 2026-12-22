# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore CustomerIoDataProvider module definition

/*  CustomerIoDeleteRelationshipsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the CustomerIoDataProvider module
public namespace CustomerIoDataProvider {

#! Request type for deleting relationships
public class CustomerIoDeleteRelationshipsRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "object_type_id": {
                "type": StringType,
                "display_name": "Object type ID",
                "short_desc": "The object type identifier",
                "desc": "The object type identifier",
                "required": True,
                "preselected": True,
            },
            "object_id": {
                "type": StringType,
                "display_name": "Object ID",
                "short_desc": "The object identifier",
                "desc": "The object identifier",
                "required": True,
                "preselected": True,
            },
            "identifiers": {
                "type": AutoListType,
                "display_name": "Identifiers",
                "short_desc": "List of identifier hashes to disconnect",
                "desc": "List of identifier hashes to disconnect from the object",
                "required": True,
                "preselected": True,
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Data provider for deleting relationships between an object and people via the Track API
public class CustomerIoDeleteRelationshipsDataProvider inherits CustomerIoDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "delete-relationships",
            "desc": "Delete relationships between an object and people in Customer.io",
            "type": "CustomerIoDeleteRelationshipsDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        const CustomerIoDeleteRelationshipsRequestDataType RequestType =
            new CustomerIoDeleteRelationshipsRequestDataType();

        #! Response type
        #! Response type: auto hash (Track API returns empty body on success)
    }

    #! Creates the object with a REST client
    constructor(CustomerIoRestClient::CustomerIoRestClientIo rest)
            : CustomerIoDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(CustomerIoRestClient::CustomerIoRestConnection conn)
            : CustomerIoDataProviderBase(conn) {
    }

    #! Returns the provider name
    string getName() {
        return "delete-relationships";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Delete relationships between an object and people in Customer.io";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        hash body = {
            "type": "object",
            "identifiers": {
                "object_type_id": req.object_type_id,
                "object_id": req.object_id,
            },
            "action": "delete_relationships",
            "cio_relationships": req.identifiers,
        };
        auto response = doTrackV2Post("entity", body);
        return response ?? {"success": True};
    }

    #! Returns the request type
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return AbstractDataProviderType::get(AutoHashType);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace CustomerIoDataProvider
