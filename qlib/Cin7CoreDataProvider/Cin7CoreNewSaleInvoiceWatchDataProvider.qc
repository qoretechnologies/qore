# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreNewSaleInvoiceWatchDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Watch provider for new authorized sale invoices
public class Cin7CoreNewSaleInvoiceWatchDataProvider inherits Cin7CoreSaleWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_NEW_SALE_INVOICE_AUTHORIZED,
            "desc": "Triggers when a new sale invoice is authorized",
            "type": "Cin7CoreNewSaleInvoiceWatchDataProvider",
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
        return EVENT_NEW_SALE_INVOICE_AUTHORIZED;
    }

    #! Returns the provider description
    *string getDesc() {
        return "Triggers when a new sale invoice is authorized";
    }

    #! Returns the values of a sale in the list that change with its invoices
    private *list<auto> getPartValues(hash<auto> sale) {
        switch (sale.CombinedInvoiceStatus) {
            case "NOT AVAILABLE":
            case "VOIDED":
                return;

            # a payment changes the status, but not the invoices
            case "AUTHORISED":
            case "PAID":
                return (sale.InvoiceNumber, sale.SaleInvoicesTotalAmount ?? sale.Updated);
        }
        # not all invoices of the sale are authorised: any change can be that one of them is now
        return (sale.Updated,);
    }

    #! Reads the authorised invoices of a sale
    private list<hash<auto>> getParts(hash<auto> sale) {
        code get = hash<auto> sub (hash<auto> record) {
            return {
                "id": record.ID,
                "time": getEndOfDay(record.InvoiceDate),
                "record": record,
            };
        };
        return (map get($1), getSaleInvoices(sale), inlist($1.Status, ("AUTHORISED", "PAID"))) ?? ();
    }

    #! Get the event name
    string getEventName() {
        return EVENT_NEW_SALE_INVOICE_AUTHORIZED;
    }

    #! Get the event data type
    AbstractDataProviderType getEventDataType() {
        return new Cin7CoreInvoiceDataType();
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns resource-specific fake example data for invoices
    hash<auto> getFakeExampleData() {
        return {
            "ID": "12345678-1234-1234-1234-123456789012",
            "SaleID": "abcdef12-3456-7890-abcd-ef1234567890",
            "InvoiceNumber": "INV-00001",
            "InvoiceDate": "2026-01-15T00:00:00",
            "DueDate": "2026-02-14T00:00:00",
            "Status": "AUTHORISED",
            "Customer": "Acme Corporation",
            "Total": 1350.00,
            "TotalTax": 100.00,
            "AmountPaid": 0.00,
            "Lines": (
                {
                    "ProductID": "0a1b2c3d-4e5f-6789-0abc-def123456789",
                    "SKU": "WIDGET-001",
                    "Name": "Standard Widget",
                    "Quantity": 50.0,
                    "Price": 25.00,
                    "Discount": 0.0,
                    "Tax": 100.00,
                    "Total": 1250.00,
                },
            ),
            "Balance": 1350.00,
        };
    }
}

} # namespace Cin7CoreDataProvider
