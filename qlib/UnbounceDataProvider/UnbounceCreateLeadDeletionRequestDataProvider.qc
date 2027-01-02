# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file UnbounceCreateLeadDeletionRequestDataProvider.qc Unbounce create lead deletion request action

/*  UnbounceCreateLeadDeletionRequestDataProvider.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the UnbounceDataProvider module
public namespace UnbounceDataProvider {

#! Unbounce create lead deletion request action data provider
public class UnbounceCreateLeadDeletionRequestDataProvider inherits UnbounceDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "create",
            "desc": "Create a lead deletion request in Unbounce for a specific page",
            "type": "UnbounceCreateLeadDeletionRequestDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        const ConstructorOptions = BaseConstructorOptions;

        static *AbstractDataProviderType ResponseType = new UnbounceLeadDeletionRequestDataType();
        static *AbstractDataProviderType RequestType =
            new UnbounceCreateLeadDeletionRequestRequestDataType();
    }

    #! Creates the object with a REST client
    constructor(*RestClientIo::RestClientIo rest) : UnbounceDataProviderBase(rest) {
    }

    #! Returns the provider name
    string getName() {
        return "create";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Create a lead deletion request in Unbounce for a specific page";
    }

    private *AbstractDataProviderType getRequestTypeImpl() {
        return new UnbounceCreateLeadDeletionRequestRequestDataType();
    }

    private *AbstractDataProviderType getResponseTypeImpl() {
        return new UnbounceLeadDeletionRequestDataType();
    }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        hash<auto> body = {} + req;
        string page_id = remove body.page_id;
        if ((body."from" && !body."to") || (body."to" && !body."from")) {
            throw "INVALID-REQUEST", "Specify both from and to for a deletion range";
        }
        if (exists body.lead_ids) {
            if (!body.lead_ids || body.all_leads) {
                throw "INVALID-REQUEST", "Provide a nonempty lead list without all_leads";
            }
            foreach string id in (body.lead_ids) {
                if (!trim(id).val()) {
                    throw "INVALID-REQUEST", "Lead IDs cannot be blank";
                }
            }
        } else if (!body.all_leads && !body."from" && !body."to") {
            throw "INVALID-REQUEST", "Select leads by ID, date range or explicit all_leads";
        }
        # Format dates if present
        if (body."from") {
            body."from" = formatDateTime(body."from");
        }
        if (body."to") {
            body."to" = formatDateTime(body."to");
        }
        return doPost("pages/" + pathId(page_id) + "/lead_deletion_request", body);
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace UnbounceDataProvider
