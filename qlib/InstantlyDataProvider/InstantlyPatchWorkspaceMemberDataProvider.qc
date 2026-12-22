# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore InstantlyDataProvider module definition

/*  InstantlyPatchWorkspaceMemberDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Request type for patching a workspace member
public class InstantlyPatchWorkspaceMemberRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "id": {
                "type": StringType,
                "display_name": "Member ID",
                "short_desc": "Workspace member UUID",
                "desc": "The unique identifier (UUID) of the workspace member to update",
                "required": True,
            },
            "role": {
                "type": StringOrNothingType,
                "display_name": "Role",
                "short_desc": "Member role",
                "desc": "The new role for the workspace member",
            },
            "first_name": {
                "type": StringOrNothingType,
                "display_name": "First name",
                "short_desc": "Member first name",
                "desc": "The new first name for the workspace member",
            },
            "last_name": {
                "type": StringOrNothingType,
                "display_name": "Last name",
                "short_desc": "Member last name",
                "desc": "The new last name for the workspace member",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Instantly patch workspace member action data provider
public class InstantlyPatchWorkspaceMemberDataProvider inherits InstantlyDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "patch-workspace-member",
            "desc": "Update a workspace member by ID in Instantly",
            "type": "InstantlyPatchWorkspaceMemberDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        const InstantlyPatchWorkspaceMemberRequestDataType RequestType =
            new InstantlyPatchWorkspaceMemberRequestDataType();

        #! Response type
        const InstantlyWorkspaceMemberDataType ResponseType = new InstantlyWorkspaceMemberDataType();
    }

    #! Creates the object with a REST client
    constructor(InstantlyRestClient::InstantlyRestClientIo rest) : InstantlyDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "patch-workspace-member";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Update a workspace member by ID in Instantly";
    }

    #! Makes the request
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doPatch(sprintf("/workspace-members/%s", req.id), req - "id");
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
