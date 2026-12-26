# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ShipStationDataProvider module definition

/*  ShipStationShipmentDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ShipStationDataProvider module
public namespace ShipStationDataProvider {

#! ShipStation shipment data type
public class ShipStationShipmentDataType inherits HashDataType {
    #! Creates the object
    constructor() : HashDataType("ShipStationShipment") {
        addQoreFields({
            "shipmentId": {
                "display_name": "Shipment ID",
                "short_desc": "Unique identifier for the shipment",
                "type": SoftIntType,
                "desc": "The unique numeric identifier for the shipment",
            },
            "orderId": {
                "display_name": "Order ID",
                "short_desc": "Associated order ID",
                "type": SoftIntOrNothingType,
                "desc": "The order ID associated with this shipment",
            },
            "orderKey": {
                "display_name": "Order key",
                "short_desc": "External order key",
                "type": SoftStringOrNothingType,
                "desc": "The external order key",
            },
            "userId": {
                "display_name": "User ID",
                "short_desc": "User who created the shipment",
                "type": SoftStringOrNothingType,
                "desc": "The user ID who created the shipment",
            },
            "customerEmail": {
                "display_name": "Customer email",
                "short_desc": "Customer email address",
                "type": SoftStringOrNothingType,
                "desc": "The customer's email address",
            },
            "orderNumber": {
                "display_name": "Order number",
                "short_desc": "Order number",
                "type": SoftStringOrNothingType,
                "desc": "The order number",
            },
            "createDate": {
                "display_name": "Create date",
                "short_desc": "Date the shipment was created",
                "type": ShipStationDateOrNothingType,
                "desc": "The date and time the shipment was created",
            },
            "shipDate": {
                "display_name": "Ship date",
                "short_desc": "Date the shipment was shipped",
                "type": ShipStationDateOrNothingType,
                "desc": "The date and time the shipment was shipped",
            },
            "shipmentCost": {
                "display_name": "Shipment cost",
                "short_desc": "Cost of the shipment",
                "type": SoftFloatOrNothingType,
                "desc": "The total cost of the shipment",
            },
            "insuranceCost": {
                "display_name": "Insurance cost",
                "short_desc": "Cost of insurance",
                "type": SoftFloatOrNothingType,
                "desc": "The cost of insurance for the shipment",
            },
            "trackingNumber": {
                "display_name": "Tracking number",
                "short_desc": "Shipment tracking number",
                "type": SoftStringOrNothingType,
                "desc": "The tracking number for the shipment",
            },
            "isReturnLabel": {
                "display_name": "Is return label",
                "short_desc": "Whether this is a return label",
                "type": SoftBoolOrNothingType,
                "desc": "Whether this shipment is a return label",
            },
            "batchNumber": {
                "display_name": "Batch number",
                "short_desc": "Batch number",
                "type": SoftStringOrNothingType,
                "desc": "The batch number if the shipment was part of a batch",
            },
            "carrierCode": {
                "display_name": "Carrier code",
                "short_desc": "Carrier code",
                "type": SoftStringOrNothingType,
                "desc": "The carrier code (e.g., `ups`, `fedex`, `stamps_com`)",
            },
            "serviceCode": {
                "display_name": "Service code",
                "short_desc": "Service code",
                "type": SoftStringOrNothingType,
                "desc": "The service code for the shipment",
            },
            "packageCode": {
                "display_name": "Package code",
                "short_desc": "Package code",
                "type": SoftStringOrNothingType,
                "desc": "The package code for the shipment",
            },
            "confirmation": {
                "display_name": "Confirmation",
                "short_desc": "Confirmation type",
                "type": SoftStringOrNothingType,
                "desc": "The confirmation type (none, delivery, signature, adult_signature, direct_signature)",
            },
            "warehouseId": {
                "display_name": "Warehouse ID",
                "short_desc": "Origin warehouse ID",
                "type": SoftIntOrNothingType,
                "desc": "The warehouse ID from which the shipment originated",
            },
            "voided": {
                "display_name": "Voided",
                "short_desc": "Whether the shipment has been voided",
                "type": SoftBoolOrNothingType,
                "desc": "Whether the shipment has been voided",
            },
            "voidDate": {
                "display_name": "Void date",
                "short_desc": "Date the shipment was voided",
                "type": ShipStationDateOrNothingType,
                "desc": "The date and time the shipment was voided (if applicable)",
            },
            "marketplaceNotified": {
                "display_name": "Marketplace notified",
                "short_desc": "Whether marketplace was notified",
                "type": SoftBoolOrNothingType,
                "desc": "Whether the marketplace was notified of the shipment",
            },
            "notifyErrorMessage": {
                "display_name": "Notify error message",
                "short_desc": "Error message from marketplace notification",
                "type": SoftStringOrNothingType,
                "desc": "Error message if marketplace notification failed",
            },
            "shipTo": {
                "display_name": "Ship to",
                "short_desc": "Destination address",
                "type": new ShipStationAddressDataType(True).getOrNothingType(),
                "desc": "The destination address for the shipment",
            },
            "weight": {
                "display_name": "Weight",
                "short_desc": "Package weight",
                "type": new ShipStationWeightDataType(True).getOrNothingType(),
                "desc": "The weight of the shipment",
            },
            "dimensions": {
                "display_name": "Dimensions",
                "short_desc": "Package dimensions",
                "type": new ShipStationDimensionsDataType(True).getOrNothingType(),
                "desc": "The dimensions of the shipment package",
            },
            "insuranceOptions": {
                "display_name": "Insurance options",
                "short_desc": "Insurance configuration",
                "type": AutoHashOrNothingType,
                "desc": "The insurance options for the shipment",
            },
            "advancedOptions": {
                "display_name": "Advanced options",
                "short_desc": "Advanced shipment options",
                "type": AutoHashOrNothingType,
                "desc": "Advanced options for the shipment",
            },
            "shipmentItems": {
                "display_name": "Shipment items",
                "short_desc": "Items in the shipment",
                "type": SoftAutoListOrNothingType,
                "desc": "List of items included in the shipment",
            },
            "labelData": {
                "display_name": "Label data",
                "short_desc": "Shipping label data",
                "type": SoftStringOrNothingType,
                "desc": "Base64-encoded label data (if requested)",
            },
            "formData": {
                "display_name": "Form data",
                "short_desc": "Customs form data",
                "type": SoftStringOrNothingType,
                "desc": "Base64-encoded customs form data (if applicable)",
            },
        });
        # a reply can have fields that the type does not name: ShipStation can add one at any time
        setDefaultOtherFieldType(AbstractDataProviderType::get(AutoType));
    }
}

} # namespace ShipStationDataProvider
