# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreAddSalePaymentDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the Cin7CoreDataProvider module
public namespace Cin7CoreDataProvider {

#! Data provider for adding a payment to a sale
public class Cin7CoreAddSalePaymentDataProvider inherits Cin7CoreDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "add-sale-payment",
            "desc": "Adds a payment to a sale in Cin7Core",
            "type": "Cin7CoreAddSalePaymentDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        static Cin7CoreAddSalePaymentRequestDataType RequestType();

        #! Response type
        static Cin7CoreSalePaymentDataType ResponseType();
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest) : Cin7CoreDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn) : Cin7CoreDataProviderBase(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : Cin7CoreDataProviderBase(options) {
    }

    #! Returns the provider name
    string getName() {
        return "add-sale-payment";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Adds a payment to a sale in Cin7Core";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        @assert(req.SaleID.val(), "SaleID is required");
        @assert(exists req.Amount, "Amount is required");
        @assert(req.Account.val(), "Account is required");

        logNotTaken(req, "PaymentMethod");
        hash<auto> invoice = getPaidInvoice(req.SaleID, req.InvoiceNumber);
        hash<auto> body = getWithValues({
            "TaskID": invoice.TaskID,
            "Type": "PAYMENT",
            "Reference": req.Reference,
            "Amount": req.Amount,
            "DatePaid": Cin7CoreDataProviderBase::formatDate(req.DatePaid ?? now()),
            "Account": req.Account,
            "CurrencyRate": invoice.CurrencyConversionRate,
        });

        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: adding payment to sale %y", req.SaleID));
        hash<auto> response = doPost("/sale/payment", body);
        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: added payment %y", response.ID));
        return response;
    }

    #! Returns the invoice that is paid: the service takes a payment for an invoice, not for a sale
    /** @param sale_id the ID of the sale
        @param number the number of the invoice; without it, the sale must have exactly one that is authorised

        @throw CIN7CORE-INVOICE-ERROR the sale has no such invoice, or it has several
    */
    private hash<auto> getPaidInvoice(string sale_id, *string number) {
        *list<auto> all = doGet("/sale/invoice", {"SaleID": sale_id}).Invoices;
        list<auto> found = (number.val()
            ? (select all, $1.InvoiceNumber == number)
            : (select all, $1.Status == "AUTHORISED")) ?? ();
        if (found.size() == 1) {
            return found[0];
        }
        if (!found) {
            throw "CIN7CORE-INVOICE-ERROR", number.val()
                ? sprintf("the sale %y has no invoice with the number %y; no payment was added", sale_id, number)
                : sprintf("the sale %y has no authorised invoice; no payment was added", sale_id);
        }
        throw "CIN7CORE-INVOICE-ERROR", sprintf("the sale %y has %d authorised invoices; enter the number of the one "
            "that is paid: %s; no payment was added", sale_id, found.size(),
            (map $1.InvoiceNumber ?? $1.TaskID, found).join(", "));
    }

    #! Returns the request type
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace Cin7CoreDataProvider
