# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreAddSaleShipmentDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Data provider for adding a shipment to a sale
public class Cin7CoreAddSaleShipmentDataProvider inherits Cin7CoreDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "add-sale-shipment",
            "desc": "Adds a shipment/tracking to a sale in Cin7Core",
            "type": "Cin7CoreAddSaleShipmentDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        static Cin7CoreAddSaleShipmentRequestDataType RequestType();

        #! Response type
        static Cin7CoreSaleShipmentDataType ResponseType();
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
        return "add-sale-shipment";
    }

    #! Returns the data provider description
    *string getDesc() {
        return "Adds a shipment/tracking to a sale in Cin7Core";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        @assert(req.SaleID.val(), "SaleID is required");

        logNotTaken(req, "TrackingUrl");
        hash<auto> fulfilment = getSaleFulfilment(req.SaleID, req.TaskID);
        string status = getStatus(req.Status ?? "DRAFT");
        # what was packed is shipped, box by box
        list<string> boxes = getBoxes(req.Lines, fulfilment.Pack.Lines);
        hash<auto> shipment = getWithValues({
            "ShipmentDate": Cin7CoreDataProviderBase::formatDate(req.ShipDate ?? now()),
            "Carrier": req.Carrier,
            "TrackingNumber": req.TrackingNumber,
            "IsShipped": status != "DRAFT",
        });
        hash<auto> body = getWithValues({
            "TaskID": fulfilment.TaskID,
            "Status": status,
            "RequireBy": exists req.RequireBy ? Cin7CoreDataProviderBase::formatDate(req.RequireBy) : NOTHING,
            "ShippingNotes": req.ShippingNotes,
            "Lines": (map shipment + {"Box": $1}, boxes),
        });

        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: adding shipment to sale %y", req.SaleID));
        hash<auto> response = doPost("/sale/fulfilment/ship", body);
        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: added shipment"));
        *hash<auto> shipped = getShipment({"Ship": response});
        return {
            "TaskID": fulfilment.TaskID,
            "SaleID": req.SaleID,
            "Status": response.Status,
            "Carrier": shipped.Carrier,
            "TrackingNumber": shipped.TrackingNumber,
            "ShipDate": shipped.ShipmentDate,
            "Lines": response.Lines ?? (),
        };
    }

    #! Returns the boxes to ship
    /** A line without a box chooses every box that has what it names; without lines, all boxes are shipped

        @param lines the lines of the form
        @param packed the lines of the pack

        @throw CIN7CORE-LINE-ERROR a line names nothing, or nothing that is packed, or it has another quantity than the
        packed one, as only whole boxes are shipped; or there is no box
    */
    private static list<string> getBoxes(*list<auto> lines, *list<auto> packed) {
        # returns what a line of the form names, with the field names of the pack; the name of a product is only used
        # without its ID and its SKU, as it can be another one there
        code get_names = hash<auto> sub (hash<auto> line) {
            return getWithValues(line{"Box", "ProductID", "SKU"} + {
                "Name": line.ProductID.val() || line.SKU.val() ? NOTHING : line.Name,
                "BatchSN": line.Batch,
                "ExpiryDate": exists line.ExpiryDate ? formatDate(line.ExpiryDate) : NOTHING,
            });
        };
        code is_same = bool sub (string key, auto given, auto value) {
            return key == "ExpiryDate"
                ? string(given).substr(0, 10) == string(value).substr(0, 10)
                : trim(string(given)).lwr() == trim(string(value)).lwr();
        };
        # a field that the pack does not have is not compared, but one field has to be the same: one of the product if
        # the line names more than a box
        code matches = bool sub (hash<auto> names, hash<auto> line) {
            list<string> given = select keys names, line{$1}.val();
            return !(select given, !is_same($1, names{$1}, line{$1}))
                && (!names || (select given, $1 != "Box" || names.size() == 1));
        };
        hash<string, bool> boxes = {};
        # for each line, the numbers of the lines of the pack that it names
        list<hash<string, bool>> named = ();
        foreach hash<auto> line in (lines ? lines : ({},)) {
            hash<auto> names = get_names(line);
            if (!names && lines) {
                throw "CIN7CORE-LINE-ERROR", sprintf("line %d has no box and no product; enter the box, the product or "
                    "the batch of the pack, or no lines to ship all boxes. Nothing was sent to Cin7 Core", $# + 1);
            }
            hash<string, bool> found = (map {string($#): True}, packed, matches(names, $1)) ?? {};
            if (!found && lines) {
                throw "CIN7CORE-LINE-ERROR", sprintf("line %d names nothing that is packed; use the box, the product "
                    "and the batch of the pack. Nothing was sent to Cin7 Core", $# + 1);
            }
            foreach string i in (keys found) {
                *string box = packed[i.toInt()].Box.val() ? packed[i.toInt()].Box : line.Box;
                if (!box.val()) {
                    throw "CIN7CORE-LINE-ERROR", "the pack has a product without a box, but Cin7 Core requires one "
                        "for a shipment; enter a line with this product and a box. Nothing was sent to Cin7 Core";
                }
                boxes{box} = True;
            }
            named += found;
        }
        if (!boxes) {
            throw "CIN7CORE-LINE-ERROR", "nothing is packed yet, so there is no box to ship. Nothing was sent to Cin7 "
                "Core";
        }
        foreach hash<auto> line in (lines) {
            if (!line.Quantity.val()) {
                continue;
            }
            list<string> mine = keys named[$#];
            # several lines can have a part of the quantity
            float quantity = foldl $1 + $2, (map float(lines[$#].Quantity), named, !($1 - mine));
            float packed_quantity = foldl $1 + $2, (map float(packed[$1.toInt()].Quantity), mine);
            if (round(quantity - packed_quantity, 4) != 0) {
                throw "CIN7CORE-LINE-ERROR", sprintf("line %d: the quantity to ship is %g, but %g is packed%s, and "
                    "Cin7 Core ships whole boxes; change the pack or leave the quantity empty. Nothing was sent to "
                    "Cin7 Core", $# + 1, quantity, packed_quantity,
                    line.Box.val() ? sprintf(" in the box %y", line.Box) : "");
            }
        }
        return keys boxes;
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

#! Request data type for adding a sale shipment
public class Cin7CoreAddSaleShipmentRequestDataType inherits HashDataType {
    public {
        #! Field definitions
        const Fields = {
            "SaleID": {
                "type": StringType,
                "display_name": "Sale ID",
                "short_desc": "The sale ID",
                "desc": "The unique identifier (GUID) of the sale",
                "required": True,
                "ref_data": "sales",
            },
            "TaskID": {
                "type": StringOrNothingType,
                "display_name": "Task ID",
                "short_desc": "Fulfilment task ID",
                "desc": "The fulfilment task ID to add shipment to. If it is empty, the only fulfilment of the sale "
                    "is used; if there are several, the step ends with an error that lists them",
            },
            "Status": {
                "type": StringOrNothingType,
                "display_name": "Status",
                "short_desc": "Status of the shipment",
                "desc": "The status of the shipment; a draft can still be changed in Cin7 Core",
                "default_value": "DRAFT",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "DRAFT",
                        "display_name": "Draft",
                        "desc": "Draft",
                    },
                    <AllowedValueInfo>{
                        "value": "PARTIALLY AUTHORISED",
                        "display_name": "Partially authorised",
                        "desc": "Partially authorised",
                    },
                    <AllowedValueInfo>{
                        "value": "AUTHORISED",
                        "display_name": "Authorised",
                        "desc": "Authorised: the shipment is finished",
                    },
                ),
            },
            "Lines": {
                "type": new ListDataType("Lines", new Cin7CoreFulfilmentLineDataType(), True),
                "display_name": "Lines",
                "short_desc": "Shipment lines",
                "desc": "The boxes to ship. Cin7 Core ships whole boxes with everything in them, so a quantity must be "
                    "the packed one. A line without a box chooses all boxes that have what it names; if there are no "
                    "lines, all boxes of the pack are shipped",
            },
            "ShipDate": {
                "type": DateOrNothingType,
                "display_name": "Ship date",
                "short_desc": "Shipment date",
                "desc": "The date the items were shipped (defaults to today)",
            },
            "Carrier": {
                "type": StringOrNothingType,
                "display_name": "Carrier",
                "short_desc": "Shipping carrier",
                "desc": "The shipping carrier name",
            },
            "TrackingNumber": {
                "type": StringOrNothingType,
                "display_name": "Tracking number",
                "short_desc": "Tracking number",
                "desc": "The shipment tracking number",
            },
            "TrackingUrl": {
                "type": StringOrNothingType,
                "display_name": "Tracking URL",
                "short_desc": "Tracking URL",
                "desc": "URL to track the shipment. Cin7 Core makes it from the carrier and the number and does not "
                    "take it, so it is not sent",
            },
            "ShippingNotes": {
                "type": StringOrNothingType,
                "display_name": "Shipping notes",
                "short_desc": "Shipping notes",
                "desc": "Notes about the shipment",
            },
            "RequireBy": {
                "type": DateOrNothingType,
                "display_name": "Required by",
                "short_desc": "Required by date",
                "desc": "Date by which shipment is required; it also becomes the required by date of the order",
            },
        };
    }

    #! Creates the object
    constructor() : HashDataType("Cin7CoreAddSaleShipmentRequestDataType") {
        addQoreFields(Fields);
    }
}

#! Response data type for sale shipment
public class Cin7CoreSaleShipmentDataType inherits HashDataType {
    public {
        #! Field definitions
        const Fields = {
            "TaskID": {
                "type": StringOrNothingType,
                "display_name": "Task ID",
                "short_desc": "Fulfilment task ID",
                "desc": "The unique identifier for the fulfilment task",
            },
            "SaleID": {
                "type": StringOrNothingType,
                "display_name": "Sale ID",
                "short_desc": "Associated sale ID",
                "desc": "The sale this shipment belongs to",
            },
            "Status": {
                "type": StringOrNothingType,
                "display_name": "Status",
                "short_desc": "Shipment status",
                "desc": "The status of the shipment",
            },
            "Carrier": {
                "type": StringOrNothingType,
                "display_name": "Carrier",
                "short_desc": "Shipping carrier",
                "desc": "The shipping carrier name",
            },
            "TrackingNumber": {
                "type": StringOrNothingType,
                "display_name": "Tracking number",
                "short_desc": "Tracking number",
                "desc": "The shipment tracking number",
            },
            "ShipDate": {
                "type": DateOrNothingType,
                "display_name": "Ship date",
                "short_desc": "Ship date",
                "desc": "The date the items were shipped",
            },
            "Lines": {
                "type": new ListDataType("Lines", new Cin7CoreFulfilmentLineDataType(), True),
                "display_name": "Lines",
                "short_desc": "Shipped lines",
                "desc": "List of shipped lines",
            },
        };
    }

    #! Creates the object
    constructor() : HashDataType("Cin7CoreSaleShipmentDataType") {
        addQoreFields(Fields);
    }
}

} # namespace Cin7CoreDataProvider
