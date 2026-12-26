# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ZohoInvoiceDataProvider module definition

/*  ZohoInvoiceDeleteInvoiceDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Zoho Invoice delete invoice data provider
public class ZohoInvoiceDeleteInvoiceDataProvider inherits ZohoInvoiceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "delete-invoice",
            "desc": "Deletes an invoice from Zoho Invoice",
            "type": "ZohoInvoiceDeleteInvoiceDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions + {
            "invoice_id": <DataProviderOptionInfo>{
                "display_name": "Invoice ID",
                "short_desc": "The invoice to delete",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The ID of the invoice to delete",
                "required": True,
            },
        };

        #! Request type
        const RequestType = new HashDataType("DeleteInvoiceRequest").addQoreFields(
            ZohoInvoiceDataProviderBase::OrganizationIdField + {
            "invoice_id": {
                "display_name": "Invoice ID",
                "type": SoftStringType,
                "desc": "The ID of the invoice to delete",
            },
        });

        #! Response type
        const ResponseType = new HashDataType("DeleteInvoiceResponse").addQoreFields({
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
        #! The invoice ID
        string invoice_id;
    }

    #! Creates the object with a REST client
    constructor(ZohoInvoiceRestClient::ZohoInvoiceRestClientIo rest) : ZohoInvoiceDataProviderBase(rest) {
    }

    #! Creates the object with options
    constructor(ZohoInvoiceRestClient::ZohoInvoiceRestClientIo rest, *hash<auto> options) : ZohoInvoiceDataProviderBase(rest) {
        if (options.invoice_id) {
            invoice_id = options.invoice_id;
        }
    }

    #! Returns the provider name
    string getName() {
        return "delete-invoice";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Deletes an invoice from Zoho Invoice";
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
        string id = getPathId("invoice_id", req.invoice_id ?? request_options.invoice_id ?? invoice_id, "delete");
        return doDelete(sprintf("/invoices/%s", id), org_id);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ZohoInvoiceDataProvider
