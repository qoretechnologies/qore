# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore InstantlyDataProvider module definition

/*  InstantlyAssignCustomTagDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the InstantlyDataProvider module
public namespace InstantlyDataProvider {

#! Request type for assigning/unassigning a custom tag
public class InstantlyAssignCustomTagRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "tag_id": {
                "type": StringType,
                "display_name": "Tag ID",
                "short_desc": "The custom tag ID",
                "desc": "The unique custom tag UUID to assign or unassign",
                "required": True,
                "preselected": True,
            },
            "resource_id": {
                "type": StringType,
                "display_name": "Resource ID",
                "short_desc": "The resource ID",
                "desc": "The unique resource UUID to assign the tag to",
                "required": True,
            },
            "resource_type": {
                "type": StringType,
                "display_name": "Resource type",
                "short_desc": "The resource type",
                "desc": "The type of resource to assign the tag to",
                "required": True,
            },
            "action": {
                "type": StringType,
                "display_name": "Action",
                "short_desc": "Assign or unassign",
                "desc": "The action to perform: `assign` or `unassign`",
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "assign", "display_name": "Assign the tag"},
                    <AllowedValueInfo>{"value": "unassign", "display_name": "Unassign the tag"},
                ),
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Data provider for assigning/unassigning a custom tag
public class InstantlyAssignCustomTagDataProvider inherits InstantlyDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "assign-custom-tag",
            "desc": "Assign or unassign a custom tag to a resource in Instantly",
            "type": "InstantlyAssignCustomTagDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        const InstantlyAssignCustomTagRequestDataType RequestType = new InstantlyAssignCustomTagRequestDataType();

        #! Response type
        const HashDataType ResponseType = new HashDataType("AssignCustomTagResponse");
    }

    #! Creates the object with a REST client
    constructor(InstantlyRestClient::InstantlyRestClientIo rest)
            : InstantlyDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "assign-custom-tag";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Assign or unassign a custom tag to a resource in Instantly";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doPost("/custom-tags/assign", req);
    }

    #! Returns the request type
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace InstantlyDataProvider
