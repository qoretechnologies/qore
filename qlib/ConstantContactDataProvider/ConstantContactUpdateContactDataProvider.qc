# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConstantContactUpdateContactDataProvider.qc Constant Contact update contact action data provider

/*  ConstantContactUpdateContactDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ConstantContactDataProvider module
public namespace ConstantContactDataProvider {

#! Constant Contact update contact action data provider
/** The service empties each core property of a contact that an update leaves out, so the contact is read first, and the
    update has its values with those of the request over them:
    - a field that is left out, or that has no value, keeps the value of the contact
    - an empty string or list empties the field; \c 0 as the birthday month or day empties the birthday
    - custom fields that are not in the request are kept
    - if the contact cannot be read, nothing is sent

    A change that is made to the contact between the two requests can be lost.
*/
public class ConstantContactUpdateContactDataProvider inherits ConstantContactDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "update",
            "desc": "Update an existing contact in Constant Contact",
            "type": "ConstantContactUpdateContactDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! The core properties of a contact that an update accepts, except the email address
        const CoreFields = (
            "first_name", "last_name", "job_title", "company_name", "birthday_month", "birthday_day", "anniversary",
        );

        #! The lists that the service's documentation names both as core properties and as parts of their own, with
        #! the fields of their elements that an update accepts
        const ListFields = {
            "custom_fields": ("custom_field_id", "value"),
            "phone_numbers": ("phone_number", "kind"),
            "street_addresses": ("kind", "street", "city", "state", "postal_code", "country"),
        };

        #! Static request type
        static ConstantContactUpdateContactRequestDataType RequestType();

        #! Static response type
        static ConstantContactContactDataType ResponseType();
    }

    #! Creates the object with a REST client
    constructor(RestClientIo::RestClientIo rest)
            : ConstantContactDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "update";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Update an existing contact in Constant Contact";
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return new ConstantContactUpdateContactRequestDataType();
    }

    #! Returns the response type
    private *AbstractDataProviderType getResponseTypeImpl() {
        return new ConstantContactContactDataType();
    }

    #! Makes the request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        string path = "contacts/" + remove req.contact_id;
        hash<auto> contact = doGet(path, {"include": ListFields.keys().join(",")});
        if (!contact.contact_id) {
            throw "CONSTANTCONTACT-API-ERROR", "the contact could not be read, so it was not updated: the response has "
                "no contact";
        }
        return doPut(path, ConstantContactUpdateContactDataProvider::getUpdate(contact, req));
    }

    #! Returns the body of the update: the values of the contact with those of the request over them
    /** @param contact the contact as the service returned it
        @param req the request without the ID of the contact
    */
    private static hash<auto> getUpdate(hash<auto> contact, hash<auto> req) {
        # NOTE: a contact with texts only must not limit the values to texts
        hash<auto!> rv = {"update_source": "Account"} + contact{CoreFields};
        if (contact.email_address) {
            rv.email_address = contact.email_address{"address", "permission_to_send"};
        }
        foreach hash<auto> i in (ListFields.pairIterator()) {
            if (contact{i.key}) {
                rv{i.key} = map $1{i.value}, contact{i.key};
            }
        }

        foreach hash<auto> i in (req.pairIterator()) {
            # for example a value of an earlier step that gave none: this is no order to empty the field
            if (!exists i.value) {
                continue;
            }
            switch (i.key) {
                case "email_address":
                    # a new address does not change the permission, unless the request has one
                    rv.email_address = (rv.email_address ?? {})
                        + (map {$1.key: $1.value}, i.value.pairIterator(), exists $1.value);
                    break;
                case "custom_fields": {
                    # an empty list empties all fields; a field without a value keeps the one that it has
                    list<auto> fields = select i.value, exists $1.value;
                    if (i.value) {
                        fields = (select (rv.custom_fields ?? ()), !inlist($1.custom_field_id,
                            (map $1.custom_field_id, fields))) + fields;
                    }
                    rv.custom_fields = fields;
                    break;
                }
                default:
                    rv{i.key} = i.value;
                    break;
            }
        }
        # the service needs both or none, and has no value for an empty birthday
        if (rv.birthday_month === 0 || rv.birthday_day === 0) {
            rv -= ("birthday_month", "birthday_day");
        }
        return rv;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ConstantContactDataProvider
