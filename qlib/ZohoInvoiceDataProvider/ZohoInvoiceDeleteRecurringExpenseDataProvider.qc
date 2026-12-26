# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ZohoInvoiceDataProvider module definition

/*  ZohoInvoiceDeleteRecurringExpenseDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Zoho Invoice delete recurring expense data provider
public class ZohoInvoiceDeleteRecurringExpenseDataProvider inherits ZohoInvoiceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "delete-recurring-expense",
            "desc": "Deletes a recurring expense from Zoho Invoice",
            "type": "ZohoInvoiceDeleteRecurringExpenseDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions + {
            "recurring_expense_id": <DataProviderOptionInfo>{
                "display_name": "Recurring expense ID",
                "short_desc": "The recurring expense to delete",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The ID of the recurring expense to delete",
                "required": True,
            },
        };

        #! Request type
        const RequestType = new HashDataType("DeleteRecurringExpenseRequest").addQoreFields(
            ZohoInvoiceDataProviderBase::OrganizationIdField + {
            "recurring_expense_id": {
                "display_name": "Recurring expense ID",
                "type": SoftStringType,
                "desc": "The ID of the recurring expense to delete",
            },
        });

        #! Response type
        const ResponseType = new HashDataType("DeleteRecurringExpenseResponse").addQoreFields({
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
        #! The recurring expense ID
        string recurring_expense_id;
    }

    #! Creates the object with a REST client
    constructor(ZohoInvoiceRestClient::ZohoInvoiceRestClientIo rest) : ZohoInvoiceDataProviderBase(rest) {
    }

    #! Creates the object with options
    constructor(ZohoInvoiceRestClient::ZohoInvoiceRestClientIo rest, *hash<auto> options) : ZohoInvoiceDataProviderBase(rest) {
        if (options.recurring_expense_id) {
            recurring_expense_id = options.recurring_expense_id;
        }
    }

    #! Returns the provider name
    string getName() {
        return "delete-recurring-expense";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Deletes a recurring expense from Zoho Invoice";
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
        string id = getPathId("recurring_expense_id",
            req.recurring_expense_id ?? request_options.recurring_expense_id ?? recurring_expense_id, "delete");
        return doDelete(sprintf("/recurringexpenses/%s", id), org_id);
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ZohoInvoiceDataProvider
