# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file GorgiasDeleteTicketDataProvider.qc Gorgias delete ticket action data provider

/*  GorgiasDeleteTicketDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the GorgiasDataProvider module
public namespace GorgiasDataProvider {

#! Request type for deleting a ticket
public class GorgiasDeleteTicketRequestDataType inherits HashDataType {
    public {
        #! Field definitions for deleting a ticket
        const Fields = {
            "ticket_id": {
                "type": IntType,
                "display_name": "Ticket ID",
                "short_desc": "The ticket to delete",
                "desc": "The ID of the ticket to delete",
                "required": True,
                "ref_data": "tickets",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Response type for delete operation
public class GorgiasDeleteTicketResponseDataType inherits HashDataType {
    public {
        const Fields = {
            "deleted": {
                "type": BoolType,
                "display_name": "Deleted",
                "short_desc": "Whether the deletion was successful",
                "desc": "Returns `True` if the ticket was successfully deleted",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Gorgias delete ticket action data provider
public class GorgiasDeleteTicketDataProvider inherits GorgiasDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "delete",
            "desc": "Delete an existing Gorgias ticket",
            "type": "GorgiasDeleteTicketDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        const ConstructorOptions = BaseConstructorOptions;

        const GorgiasDeleteTicketResponseDataType ResponseType = new GorgiasDeleteTicketResponseDataType();
    }

    constructor(RestClientIo::RestClientIo rest) : GorgiasDataProviderBase(rest) {
    }

    string getName() {
        return "delete";
    }

    *string getDesc() {
        return "Delete an existing Gorgias ticket";
    }

    private *AbstractDataProviderType getRequestTypeImpl() {
        return new GorgiasDeleteTicketRequestDataType();
    }

    private *AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        doDelete("tickets/" + req.ticket_id);
        return {"deleted": True};
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace GorgiasDataProvider
