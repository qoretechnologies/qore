# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreStockLevelUpdateWatchDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Watch constructor options of the trigger for stock levels
/** @since Cin7CoreDataProvider 1.5
*/
public const StockWatchConstructorOptions = WatchConstructorOptions + {
    "since": <DataProviderOptionInfo>{
        "display_name": "Since",
        "short_desc": "Not used: Cin7Core does not tell when a stock level has changed",
        "type": AbstractDataProviderType::get(DateOrNothingType),
        "desc": "This value is not used: Cin7Core does not tell when a stock level has changed. The first poll reads "
            "all stock levels, and each later change is reported.",
    },
};

#! Watch provider for stock level updates
public class Cin7CoreStockLevelUpdateWatchDataProvider inherits Cin7CoreWatchDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": EVENT_STOCK_LEVEL_UPDATE,
            "desc": "Triggers when stock/inventory levels change",
            "type": "Cin7CoreStockLevelUpdateWatchDataProvider",
            "supports_observable": True,
            "constructor_options": StockWatchConstructorOptions,
        };

        #! The quantities of a line of the list that are compared
        const Quantities = ("OnHand", "Allocated", "Available", "OnOrder", "InTransit");
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest, *hash<auto> options)
            : Cin7CoreWatchDataProviderBase(rest, options) {
        learn_changes = True;
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn, *hash<auto> options)
            : Cin7CoreWatchDataProviderBase(conn, options) {
        learn_changes = True;
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : Cin7CoreWatchDataProviderBase(options) {
        learn_changes = True;
    }

    #! Returns the provider name
    string getName() {
        return EVENT_STOCK_LEVEL_UPDATE;
    }

    #! Returns the provider description
    *string getDesc() {
        return "Triggers when stock/inventory levels change";
    }

    #! Returns the request for the list
    private hash<auto> getListRequest() {
        return {
            "path": "/ref/productavailability",
            # the service does not tell when a quantity has changed: the whole list is read
            "params": {},
            "list": "ProductAvailabilityList",
        };
    }

    #! Get the unique ID from a product availability record
    string getRecordId(hash<auto> record) {
        # the list has a line for each product, location, bin, batch and expiry date; the IDs of all lines are stored in
        # the position
        return getRecordDigest({
            "product": record.ID,
            "location": record.Location,
            "bin": record.Bin,
            "batch": record.Batch,
            "expiry": record.ExpiryDate,
        }).substr(0, 20);
    }

    #! Returns the quantities of a line
    private string getRecordChange(hash<auto> record) {
        return (map string(record{$1} ?? 0), Quantities).join("/");
    }

    #! Reports a line of the list if a quantity has changed
    /** The first complete reading of the list only learns the quantities: no line of it is a change
    */
    private bool reportRecord(hash<auto> record, reference<hash<string, string>> delivered) {
        if (learn_changes) {
            delivered{getRecordId(record)} = getRecordChange(record);
            return True;
        }
        return Cin7CoreWatchDataProviderBase::reportRecord(record, \delivered);
    }

    #! Returns the values that the position has besides those of the base class
    private hash<auto> getCheckpointValues() {
        return {"has_quantities": True};
    }

    #! Restores the position
    private restoreCheckpoint(hash<auto> checkpoint) {
        Cin7CoreWatchDataProviderBase::restoreCheckpoint(checkpoint);
        # an earlier version stored the lines without their quantities
        if (checkpoint.has_quantities !== True) {
            seen_ids = {};
            learn_changes = True;
        }
    }

    #! Get the event name
    string getEventName() {
        return EVENT_STOCK_LEVEL_UPDATE;
    }

    #! Get the event data type
    AbstractDataProviderType getEventDataType() {
        return new Cin7CoreProductAvailabilityDataType();
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns resource-specific fake example data for stock levels
    hash<auto> getFakeExampleData() {
        return {
            "ID": "12345678-1234-1234-1234-123456789012",
            "SKU": "WIDGET-001",
            "Name": "Standard Widget",
            "Barcode": "1234567890123",
            "Location": "Main Warehouse",
            "Bin": "A1-B2",
            "OnHand": 150.0,
            "Allocated": 25.0,
            "Available": 125.0,
            "OnOrder": 50.0,
            "InTransit": 10.0,
        };
    }
}

} # namespace Cin7CoreDataProvider
