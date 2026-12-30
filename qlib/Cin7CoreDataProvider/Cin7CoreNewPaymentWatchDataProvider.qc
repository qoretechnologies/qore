# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreNewPaymentWatchDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Watch provider for new sale payments
public class Cin7CoreNewPaymentWatchDataProvider inherits Cin7CoreSaleWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_NEW_PAYMENT,
            "desc": "Triggers when a new payment is added to a sale",
            "type": "Cin7CoreNewPaymentWatchDataProvider",
            "supports_observable": True,
            "constructor_options": WatchConstructorOptions,
        };
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest, *hash<auto> options)
            : Cin7CoreSaleWatchDataProviderBase(rest, options) {
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn, *hash<auto> options)
            : Cin7CoreSaleWatchDataProviderBase(conn, options) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : Cin7CoreSaleWatchDataProviderBase(options) {
    }

    #! Returns the provider name
    string getName() {
        return EVENT_NEW_PAYMENT;
    }

    #! Returns the provider description
    *string getDesc() {
        return "Triggers when a new payment is added to a sale";
    }

    #! Returns the values of a sale in the list that change with its payments
    private *list<auto> getPartValues(hash<auto> sale) {
        if (!sale.PaidAmount && !sale.CombinedPaymentTotal
                && inlist(sale.CombinedPaymentStatus, ("UNPAID", "VOIDED"))) {
            return;
        }
        return (sale.PaidAmount, sale.CombinedPaymentTotal, sale.CombinedPaymentStatus);
    }

    #! Reads the payments of a sale; a refund is not a payment
    private list<hash<auto>> getParts(hash<auto> sale) {
        *list<auto> payments = doGet("/sale/payment", {"SaleID": sale.SaleID});
        code get = hash<auto> sub (hash<auto> payment) {
            return {
                "id": payment.ID,
                # the time has whole seconds: this is the end of the second
                "time": payment.DateCreated.val() ? date(payment.DateCreated.substr(0, 19) + "Z") + 1s : NOTHING,
                "record": payment{keys Cin7CoreSalePaymentDataType::Fields},
            };
        };
        return (map get($1), payments, $1.Type.lwr() != "refund") ?? ();
    }

    #! Get the event name
    string getEventName() {
        return EVENT_NEW_PAYMENT;
    }

    #! Get the event data type
    AbstractDataProviderType getEventDataType() {
        return new Cin7CoreSalePaymentDataType();
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns resource-specific fake example data for payments
    hash<auto> getFakeExampleData() {
        return {
            "ID": "12345678-1234-1234-1234-123456789012",
            "SaleID": "abcdef12-3456-7890-abcd-ef1234567890",
            "SaleOrderNumber": "SO-00001",
            "InvoiceNumber": "INV-00001",
            "Reference": "TXN-12345",
            "Amount": 150.00,
            "DatePaid": "2026-01-15T00:00:00",
            "Account": "718",
            "CurrencyRate": 1.0,
        };
    }
}

} # namespace Cin7CoreDataProvider
