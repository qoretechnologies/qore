# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore WooCommerceDataProvider module definition

/*  WooCommerceCreateOrderDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the WooCommerceDataProvider module
public namespace WooCommerceDataProvider {

#! Request type for creating an order
public class WooCommerceCreateOrderRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "customer_id": {
                "display_name": "Customer ID",
                "type": IntOrNothingType,
                "desc": "The customer ID for the order",
                "example_value": 1,
                "ref_data": "customers",
                "preselected": True,
            },
            "status": {
                "display_name": "Status",
                "type": StringOrNothingType,
                "desc": "Order status",
                "allowed_values": OrderStatusAllowedValues,
                "preselected": True,
            },
            "billing": {
                "display_name": "Billing",
                "type": new WooCommerceBillingAddressDataType(AutoHashOrNothingType),
                "desc": "Billing address data",
                "preselected": True,
            },
            "shipping": {
                "display_name": "Shipping",
                "type": new WooCommerceShippingAddressDataType(AutoHashOrNothingType),
                "desc": "Shipping address data",
            },
            "line_items": {
                "display_name": "Line items",
                "type": new ListDataType("LineItems", new WooCommerceLineItemDataType(), True),
                "desc": "List of line items (products) for the order",
                "preselected": True,
            },
            "payment_method": {
                "display_name": "Payment method",
                "type": StringOrNothingType,
                "desc": "Payment method identifier (e.g., `bacs`, `paypal`)",
                "example_value": "bacs",
            },
            "payment_method_title": {
                "display_name": "Payment method title",
                "type": StringOrNothingType,
                "desc": "Human-readable payment method title",
                "example_value": "Direct Bank Transfer",
            },
            "set_paid": {
                "display_name": "Set paid",
                "type": SoftBoolOrNothingType,
                "desc": "If `True`, the order is marked as paid",
                "example_value": False,
            },
            "currency": {
                "display_name": "Currency",
                "type": StringOrNothingType,
                "desc": "Three-letter ISO currency code (e.g., `USD`, `EUR`)",
                "example_value": "USD",
            },
            "shipping_lines": {
                "display_name": "Shipping lines",
                "type": new ListDataType("ShippingLines", new WooCommerceShippingLineDataType(), True),
                "desc": "List of shipping lines for the order",
            },
            "fee_lines": {
                "display_name": "Fee lines",
                "type": new ListDataType("FeeLines", new WooCommerceFeeLineDataType(), True),
                "desc": "List of fee lines for the order",
            },
            "coupon_lines": {
                "display_name": "Coupon lines",
                "type": new ListDataType("CouponLines", new WooCommerceCouponLineDataType(), True),
                "desc": "List of coupon lines for the order",
            },
            "customer_note": {
                "display_name": "Customer note",
                "type": StringOrNothingType,
                "desc": "Note left by the customer during checkout",
                "example_value": "Please deliver before noon.",
            },
            "parent_id": {
                "display_name": "Parent order ID",
                "type": IntOrNothingType,
                "desc": "Parent order ID (`0` for orders with no parent)",
                "ref_data": "orders",
            },
            "transaction_id": {
                "display_name": "Transaction ID",
                "type": StringOrNothingType,
                "desc": "Unique payment provider transaction ID for the order",
                "example_value": "ch_1ABCD2EFGH3IJKL4",
            },
            "created_via": {
                "display_name": "Created via",
                "type": StringOrNothingType,
                "desc": "Identifier showing where the order originated (e.g. `rest-api`, `checkout`); can only be "
                    "set when creating the order",
                "example_value": "rest-api",
            },
            "meta_data": {
                "display_name": "Meta data",
                "type": new ListDataType("MetaData", new WooCommerceMetaDataType(), True),
                "desc": "List of metadata key-value pairs for the order",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Data provider for creating a new WooCommerce order
public class WooCommerceCreateOrderDataProvider inherits WooCommerceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "create",
            "desc": "Creates a new WooCommerce order",
            "type": "WooCommerceCreateOrderDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        const WooCommerceCreateOrderRequestDataType RequestType = new WooCommerceCreateOrderRequestDataType();

        #! Response type
        const WooCommerceOrderDataType ResponseType = new WooCommerceOrderDataType();
    }

    #! Creates the object with a REST client
    constructor(WooCommerceRestClient::WooCommerceRestClientIo rest)
            : WooCommerceDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(WooCommerceRestClient::WooCommerceRestConnection conn) : WooCommerceDataProviderBase(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : WooCommerceDataProviderBase(options) {
    }

    #! Returns the provider name
    string getName() {
        return "create";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Creates a new WooCommerce order";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doPost("orders", {} + req);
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

} # namespace WooCommerceDataProvider
