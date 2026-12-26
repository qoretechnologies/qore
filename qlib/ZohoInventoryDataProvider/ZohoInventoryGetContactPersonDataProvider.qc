# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ZohoInventoryGetContactPersonDataProvider.qc Zoho Inventory get contact person action data provider

/*  ZohoInventoryGetContactPersonDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ZohoInventoryDataProvider module
public namespace ZohoInventoryDataProvider {

#! Zoho Inventory get contact person data provider
public class ZohoInventoryGetContactPersonDataProvider inherits ZohoInventoryDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "get-contact-person",
            "desc": "Gets details of a specific contact person from Zoho Inventory",
            "type": "ZohoInventoryGetContactPersonDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions + {
            "contact_id": <DataProviderOptionInfo>{
                "display_name": "Contact ID",
                "short_desc": "The parent contact",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The ID of the contact that the contact person belongs to",
                "required": True,
            },
            "contact_person_id": <DataProviderOptionInfo>{
                "display_name": "Contact person ID",
                "short_desc": "The contact person to retrieve",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The ID of the contact person to retrieve",
                "required": True,
            },
        };

        #! Request type
        const RequestType = new HashDataType("ZohoInventoryGetContactPersonRequest").addQoreFields(
            ZohoInventoryDataProviderBase::OrganizationIdField + {
            "contact_id": {
                "display_name": "Contact ID",
                "type": SoftStringType,
                "desc": "The ID of the contact that the contact person belongs to",
            },
            "contact_person_id": {
                "display_name": "Contact person ID",
                "type": SoftStringType,
                "desc": "The ID of the contact person to retrieve",
            },
        });
    }

    private {
        #! The contact ID
        string contact_id;

        #! The contact person ID
        string contact_person_id;
    }

    #! Creates the object with a REST client
    constructor(ZohoInventoryRestClient::ZohoInventoryRestClientIo rest) : ZohoInventoryDataProviderBase(rest) {
    }

    #! Creates the object with options
    constructor(ZohoInventoryRestClient::ZohoInventoryRestClientIo rest, *hash<auto> options) : ZohoInventoryDataProviderBase(rest) {
        if (options.contact_id) {
            contact_id = options.contact_id;
        }
        if (options.contact_person_id) {
            contact_person_id = options.contact_person_id;
        }
    }

    #! Returns the provider name
    string getName() {
        return "get-contact-person";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Gets details of a specific contact person from Zoho Inventory";
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *AbstractDataProviderType getResponseTypeImpl() {
        return new ZohoInventoryContactPersonDataType();
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string org_id = getRequiredOrganizationId(getOrganizationIdFromReq(\req));
        string id = getPathId("contact_person_id",
            req.contact_person_id ?? request_options.contact_person_id ?? contact_person_id, "get");
        string parent_id = getPathId("contact_id", req.contact_id ?? request_options.contact_id ?? contact_id, "get");
        hash<auto> response = doGet(sprintf("/contacts/%s/contactpersons/%s", parent_id, id), NOTHING, org_id);
        return response.contact_person;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ZohoInventoryDataProvider
