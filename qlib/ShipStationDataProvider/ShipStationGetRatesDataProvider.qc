# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ShipStationDataProvider module definition

/*  ShipStationGetRatesDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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


#! Request type for the get-rates action
public class ShipStationGetRatesRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "carrierCode": {
                "type": StringType,
                "display_name": "Carrier code",
                "short_desc": "The shipping carrier code",
                "desc": "The carrier code (e.g., `ups`, `fedex`, `stamps_com`)",
                "required": True,
                "preselected": True,
            },
            "fromPostalCode": {
                "type": StringType,
                "display_name": "From postal code",
                "short_desc": "Origin postal code",
                "desc": "The postal code the package ships from",
                "required": True,
                "preselected": True,
            },
            "toCountry": {
                "type": StringType,
                "display_name": "To country",
                "short_desc": "Destination country",
                "desc": "The two-letter ISO country code of the destination (e.g., `US`)",
                "required": True,
                "preselected": True,
            },
            "toPostalCode": {
                "type": StringType,
                "display_name": "To postal code",
                "short_desc": "Destination postal code",
                "desc": "The postal code of the destination",
                "required": True,
                "preselected": True,
            },
            "weight": {
                "type": new ShipStationWeightDataType(),
                "display_name": "Weight",
                "short_desc": "Package weight",
                "desc": "The weight of the package",
                "required": True,
                "preselected": True,
            },
            "serviceCode": {
                "type": SoftStringOrNothingType,
                "display_name": "Service code",
                "short_desc": "The carrier service code",
                "desc": "The carrier's service code (e.g., `usps_priority_mail`); list a carrier's "
                    "services with the `list-services` action",
                "preselected": True,
            },
            "packageCode": {
                "type": SoftStringOrNothingType,
                "display_name": "Package code",
                "short_desc": "The carrier package code",
                "desc": "The carrier's package code (e.g., `package`); list a carrier's packages with "
                    "the `list-packages` action",
            },
            "toState": {
                "type": SoftStringOrNothingType,
                "display_name": "To state",
                "short_desc": "Destination state",
                "desc": "The two-letter state or province code of the destination",
            },
            "toCity": {
                "type": SoftStringOrNothingType,
                "display_name": "To city",
                "short_desc": "Destination city",
                "desc": "The city of the destination",
            },
            "dimensions": {
                "type": new ShipStationDimensionsDataType().getOrNothingType(),
                "display_name": "Dimensions",
                "short_desc": "Package dimensions",
                "desc": "The dimensions of the package",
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
            "residential": {
                "type": SoftBoolOrNothingType,
                "display_name": "Residential",
                "short_desc": "Residential destination",
                "desc": "Whether the destination is a residential address",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! One shipping rate returned by the get-rates action
public class ShipStationRateDataType inherits HashDataType {
    public {
        const Fields = {
            "serviceName": {
                "type": SoftStringOrNothingType,
                "display_name": "Service name",
                "short_desc": "The service name",
                "desc": "The name of the carrier service",
            },
            "serviceCode": {
                "type": SoftStringOrNothingType,
                "display_name": "Service code",
                "short_desc": "The service code",
                "desc": "The carrier's code of the service",
            },
            "shipmentCost": {
                "type": SoftFloatOrNothingType,
                "display_name": "Shipment cost",
                "short_desc": "The shipping cost",
                "desc": "The cost of the shipment",
            },
            "otherCost": {
                "type": SoftFloatOrNothingType,
                "display_name": "Other cost",
                "short_desc": "Other costs",
                "desc": "Other costs of the shipment, such as insurance or a confirmation",
            },
        };
    }

    constructor() : HashDataType("ShipStationRate") {
        addQoreFields(Fields);
        # a reply can have fields that the type does not name: ShipStation can add one at any time
        setDefaultOtherFieldType(AbstractDataProviderType::get(AutoType));
    }
}

#! Response type for the get-rates action
public class ShipStationGetRatesResponseDataType inherits HashDataType {
    public {
        const Fields = {
            "rates": {
                "type": new ListDataType("ShipStationRateList", new ShipStationRateDataType()),
                "display_name": "Rates",
                "short_desc": "The available rates",
                "desc": "One rate for each service of the carrier that can ship the package",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
        # a reply can have fields that the type does not name: ShipStation can add one at any time
        setDefaultOtherFieldType(AbstractDataProviderType::get(AutoType));
    }
}

#! Data provider for the get-rates action
/** Get the shipping rates of a carrier for a package
*/
public class ShipStationGetRatesDataProvider inherits ShipStationDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "get-rates",
            "desc": "Get the shipping rates of a carrier for a package",
            "type": "ShipStationGetRatesDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        static ShipStationGetRatesRequestDataType RequestType();

        #! Response type
        static ShipStationGetRatesResponseDataType ResponseType();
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
        return "get-rates";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Get the shipping rates of a carrier for a package";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        @debug(log(LoggerLevel::DEBUG, "doRequestImpl: getting %y rates", req.carrierCode));
        # ShipStation answers with a list of rates, given here under rates
        return {"rates": doPostList("/shipments/getrates", req)};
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
