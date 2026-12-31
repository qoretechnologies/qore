# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreSaleTrackingWatchDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Watch provider for sale tracking changes
public class Cin7CoreSaleTrackingWatchDataProvider inherits Cin7CoreSaleWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_SALE_TRACKING_CHANGED,
            "desc": "Triggers when a shipment of a sale gets a tracking number, or another one",
            "type": "Cin7CoreSaleTrackingWatchDataProvider",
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
        return EVENT_SALE_TRACKING_CHANGED;
    }

    #! Returns the provider description
    *string getDesc() {
        return "Triggers when a shipment of a sale gets a tracking number, or another one";
    }

    #! Returns the values of a sale in the list that change with its tracking numbers
    private *list<auto> getPartValues(hash<auto> sale) {
        *string numbers = sale.CombinedTrackingNumbers;
        if (!numbers.val()) {
            return;
        }
        # the field has 256 characters: if it is full, it does not show each change
        return (numbers, numbers.size() < 256 ? NOTHING : sale.Updated);
    }

    #! Reads the shipments of a sale that have a tracking number
    private list<hash<auto>> getParts(hash<auto> sale) {
        *list<auto> fulfilments = doGet("/sale/fulfilment", {"SaleID": sale.SaleID}).Fulfilments;
        list<hash<auto>> rv = ();
        foreach hash<auto> fulfilment in (fulfilments) {
            foreach hash<auto> shipment in (fulfilment.Ship.Lines) {
                if (!shipment.TrackingNumber.val()) {
                    continue;
                }
                rv += {
                    # another number is a change to report
                    "id": getRecordDigest({
                        "shipment": shipment.ID ?? fulfilment.TaskID,
                        "number": shipment.TrackingNumber,
                    }).substr(0, 16),
                    "time": getEndOfDay(shipment.ShipmentDate),
                    "record": getFulfilment(fulfilment, sale.SaleID, sale.OrderNumber, shipment),
                };
            }
        }
        return rv;
    }

    #! Returns the shipments that stay known
    /** Only those that the sale has now: a tracking number that is replaced and then comes back is a change again
    */
    private list<string> getRemembered(list<string> done, list<string> current) {
        return select done, inlist($1, current);
    }

    #! Get the event name
    string getEventName() {
        return EVENT_SALE_TRACKING_CHANGED;
    }

    #! Get the event data type
    AbstractDataProviderType getEventDataType() {
        return new Cin7CoreFulfilmentDataType();
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns resource-specific fake example data for tracking/fulfilment
    hash<auto> getFakeExampleData() {
        return {
            "TaskID": "12345678-1234-1234-1234-123456789012",
            "SaleID": "abcdef12-3456-7890-abcd-ef1234567890",
            "SaleOrderNumber": "SO-00001",
            "Status": "FULFILLED",
            "Location": "Main Warehouse",
            "Lines": (
                {
                    "ProductID": "0a1b2c3d-4e5f-6789-0abc-def123456789",
                    "SKU": "WIDGET-001",
                    "Name": "Standard Widget",
                    "Quantity": 50.0,
                },
            ),
            "Carrier": "FedEx",
            "TrackingNumber": "794644790196",
            "ShippedDate": "2026-01-16T00:00:00",
        };
    }
}

} # namespace Cin7CoreDataProvider
