# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ShipStationDataProvider module definition

/*  ShipStationCreateLabelForOrderDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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


#! Request type for the create-label-for-order action
public class ShipStationCreateLabelForOrderRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "orderId": {
                "type": IntType,
                "display_name": "Order ID",
                "short_desc": "The order to create the label for",
                "desc": "The ShipStation order ID; the label ships the order's items to its ship-to "
                    "address",
                "required": True,
                "preselected": True,
            },
            "carrierCode": {
                "type": StringType,
                "display_name": "Carrier code",
                "short_desc": "The shipping carrier code",
                "desc": "The carrier code (e.g., `ups`, `fedex`, `stamps_com`)",
                "required": True,
                "preselected": True,
            },
            "serviceCode": {
                "type": StringType,
                "display_name": "Service code",
                "short_desc": "The carrier service code",
                "desc": "The carrier's service code (e.g., `usps_priority_mail`); list a carrier's "
                    "services with the `list-services` action",
                "required": True,
                "preselected": True,
            },
            "shipDate": {
                "type": DateType,
                "display_name": "Ship date",
                "short_desc": "The date the package ships",
                "desc": "The date the package ships; it is sent to ShipStation as `YYYY-MM-DD`",
                "required": True,
                "preselected": True,
            },
            "packageCode": {
                "type": SoftStringOrNothingType,
                "display_name": "Package code",
                "short_desc": "The carrier package code",
                "desc": "The carrier's package code (e.g., `package`); list a carrier's packages with "
                    "the `list-packages` action",
            },
            "weight": {
                "type": new ShipStationWeightDataType().getOrNothingType(),
                "display_name": "Weight",
                "short_desc": "Package weight",
                "desc": "The weight of the package",
                "preselected": True,
            },
            "confirmation": {
                "type": SoftStringOrNothingType,
                "display_name": "Confirmation",
                "short_desc": "Delivery confirmation type",
                "desc": "The delivery confirmation type",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "none", "desc": "No confirmation"},
                    <AllowedValueInfo>{"value": "delivery", "desc": "Delivery confirmation"},
                    <AllowedValueInfo>{"value": "signature", "desc": "Signature required"},
                    <AllowedValueInfo>{"value": "adult_signature", "desc": "Adult signature required"},
                    <AllowedValueInfo>{"value": "direct_signature", "desc": "Direct signature required"},
                ),
            },
            "dimensions": {
                "type": new ShipStationDimensionsDataType().getOrNothingType(),
                "display_name": "Dimensions",
                "short_desc": "Package dimensions",
                "desc": "The dimensions of the package",
            },
            "insuranceOptions": {
                "type": AutoHashOrNothingType,
                "display_name": "Insurance options",
                "short_desc": "Shipment insurance",
                "desc": "Insurance for the shipment: `provider` (`shipsurance`, `carrier` or "
                    "`provider`), `insureShipment` and `insuredValue`",
            },
            "internationalOptions": {
                "type": AutoHashOrNothingType,
                "display_name": "International options",
                "short_desc": "Customs information",
                "desc": "Customs information for an international shipment: `contents`, `customsItems` "
                    "and `nonDelivery`",
            },
            "advancedOptions": {
                "type": AutoHashOrNothingType,
                "display_name": "Advanced options",
                "short_desc": "Advanced label options",
                "desc": "Advanced options, such as `warehouseId`, `billToParty`, `billToAccount` or "
                    "`customField1`",
            },
            "testLabel": {
                "type": SoftBoolOrNothingType,
                "display_name": "Test label",
                "short_desc": "Create a test label",
                "desc": "Whether to create a test label, which is not charged and cannot be shipped with",
                "preselected": True,
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Data provider for the create-label-for-order action
/** Create a shipping label for an order
*/
public class ShipStationCreateLabelForOrderDataProvider inherits ShipStationDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "create-label-for-order",
            "desc": "Create a shipping label for an order",
            "type": "ShipStationCreateLabelForOrderDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        const ShipStationCreateLabelForOrderRequestDataType RequestType = new ShipStationCreateLabelForOrderRequestDataType();

        #! Response type
        const ShipStationShipmentDataType ResponseType = new ShipStationShipmentDataType();
    }

    #! Creates the object with a REST client
    constructor(ShipStationRestClient::ShipStationRestClientIo rest)
            : ShipStationDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(ShipStationRestClient::ShipStationRestConnection conn) : ShipStationDataProviderBase(conn) {
    }

    #! Returns the provider name
    string getName() {
        return "create-label-for-order";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Create a shipping label for an order";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: creating a %y label", req.carrierCode));
        return doPost("/orders/createlabelfororder",
            ShipStationCreateLabelDataProvider::serializeLabelRequest(req));
    }

    #! Returns the request type
    private *DataProvider::AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *DataProvider::AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace ShipStationDataProvider
