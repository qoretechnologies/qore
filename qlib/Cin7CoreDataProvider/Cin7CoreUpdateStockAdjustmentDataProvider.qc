# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreUpdateStockAdjustmentDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Data provider for updating a stock adjustment
public class Cin7CoreUpdateStockAdjustmentDataProvider inherits Cin7CoreDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "update-stock-adjustment",
            "desc": "Updates an existing stock adjustment in Cin7Core",
            "type": "Cin7CoreUpdateStockAdjustmentDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        static Cin7CoreUpdateStockAdjustmentRequestDataType RequestType();

        #! Response type
        static Cin7CoreStockAdjustmentDataType ResponseType();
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
        return "update-stock-adjustment";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Updates an existing stock adjustment in Cin7Core";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        @assert(req.TaskID.val(), "TaskID is required");

        *string status = req.Status.val() ? getStockStatus(req.Status) : NOTHING;
        # the service wants the whole adjustment, so the values that are not given are read first
        hash<auto> old = doGet("/stockadjustment", {"TaskID": req.TaskID});
        hash<auto> body = getWithValues(old{"EffectiveDate", "Status", "Account", "Reference", "Comment"}
                # without "UpdateOnHand", the service sets the available quantity
                + {"TaskID": req.TaskID, "UpdateOnHand": True, "Lines": req.Lines
                    ? getStockLines(req.Lines, req.Location.val()
                        ? req.Location
                        : getStockAdjustment(old).Location)
                    : getOldLines(old, req.Location)})
            + getWithValues({
                "Status": status,
                "Account": req.Account,
                "Comment": req.Memo,
            });
        if (exists req.AdjustmentDate) {
            body.EffectiveDate = Cin7CoreDataProviderBase::formatDate(req.AdjustmentDate);
        }

        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: updating stock adjustment %y", req.TaskID));
        hash<auto> response = doPut("/stockadjustment", body);
        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: updated stock adjustment"));
        return getStockAdjustment(response);
    }

    #! Returns the lines that the stock adjustment has now, as the service takes them
    /** @param adjustment the stock adjustment as the service gives it
        @param location another location for the lines

        @throw CIN7CORE-LINE-ERROR a line cannot be sent back, as it has no quantity or no unit cost
    */
    private static list<hash<auto>> getOldLines(hash<auto> adjustment, *string location) {
        # a line of a product that is in stock has its new quantity under another name
        list<auto> lines = (map $1 + {"Quantity": $1.Quantity ?? $1.Adjustment}, adjustment.ExistingStockLines) ?? ();
        lines += adjustment.NewStockLines ?? ();
        # the service requires both, but does not document the unit cost for a product that is in stock
        *hash<auto> line = (select lines, !exists $1.Quantity || !exists $1.UnitCost)[0];
        if (line) {
            throw "CIN7CORE-LINE-ERROR", sprintf("Cin7 Core gives the line of the product %y without its %s, so the "
                "lines of this stock adjustment cannot be kept; enter all lines", line.SKU ?? line.ProductID,
                exists line.Quantity ? "unit cost" : "quantity");
        }
        code get = hash<auto> sub (hash<auto> line) {
            hash<auto> place = getLocation(location);
            # the other fields of a line are only for reading
            return getWithValues(line{"ProductID", "SKU", "ProductName", "Quantity", "UnitCost", "BatchSN",
                "ExpiryDate", "ReceivedDate", "Comments"} + (place ? place : line{"LocationID", "Location"}));
        };
        return (map get($1), lines) ?? ();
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

#! Request data type for updating a stock adjustment
public class Cin7CoreUpdateStockAdjustmentRequestDataType inherits HashDataType {
    public {
        #! Field definitions
        const Fields = {
            "TaskID": {
                "type": StringType,
                "display_name": "Task ID",
                "short_desc": "The stock adjustment task ID",
                "desc": "The unique identifier (GUID) of the stock adjustment to update",
                "required": True,
            },
            "Location": {
                "type": StringOrNothingType,
                "display_name": "Location",
                "short_desc": "Warehouse location",
                "desc": "The warehouse location for the adjustment",
                "ref_data": "locations",
            },
            "Lines": {
                "type": new ListDataType("Lines", new Cin7CoreStockAdjustmentLineDataType(), True),
                "display_name": "Lines",
                "short_desc": "Adjustment lines",
                "desc": "List of products with their new stock quantities. They replace all lines of the adjustment; "
                    "if there are none here, it keeps its own",
            },
            "AdjustmentDate": {
                "type": DateOrNothingType,
                "display_name": "Adjustment date",
                "short_desc": "Date of adjustment",
                "desc": "The date of the stock adjustment",
            },
            "Account": {
                "type": StringOrNothingType,
                "display_name": "Account",
                "short_desc": "Expense account",
                "desc": "The expense account for the adjustment",
            },
            "Memo": {
                "type": StringOrNothingType,
                "display_name": "Memo",
                "short_desc": "Memo/notes",
                "desc": "Notes about the adjustment",
            },
            "Status": {
                "type": StringOrNothingType,
                "display_name": "Status",
                "short_desc": "Adjustment status",
                "desc": "The status of the adjustment; only `COMPLETED` changes the stock",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "DRAFT",
                        "display_name": "Draft",
                        "desc": "Draft: the stock does not change",
                    },
                    <AllowedValueInfo>{
                        "value": "COMPLETED",
                        "display_name": "Completed",
                        "desc": "Completed: the stock changes",
                    },
                ),
                # the names until now reach the step, which explains why it does not take them any more
                "allowed_values_creatable": True,
            },
        };
    }

    #! Creates the object
    constructor() : HashDataType("Cin7CoreUpdateStockAdjustmentRequestDataType") {
        addQoreFields(Fields);
    }
}

} # namespace Cin7CoreDataProvider
