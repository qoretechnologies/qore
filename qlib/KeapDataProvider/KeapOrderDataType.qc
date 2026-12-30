# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KeapDataProvider module definition

/*  KeapOrderDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KeapDataProvider module
public namespace KeapDataProvider {

#! Keap order record type
public class KeapOrderDataType inherits HashDataType {
    private {
        #! Field definitions for Keap orders
        const Fields = {
            "id": {
                "type": StringType,
                "display_name": "ID",
                "short_desc": "The order ID",
                "desc": "The unique identifier of the order",
            },
            "title": {
                "type": StringOrNothingType,
                "display_name": "Title",
                "short_desc": "The order title",
                "desc": "The title of the order",
                "example_value": "Order #1001",
            },
            "contact": {
                "type": new KeapContactRefDataType(AutoHashOrNothingType),
                "display_name": "Contact",
                "short_desc": "The associated contact",
                "desc": "The contact associated with this order",
            },
            "order_date": {
                "type": DateOrNothingType,
                "display_name": "Order date",
                "short_desc": "When the order was placed",
                "desc": "The date when the order was placed",
            },
            "status": {
                "type": StringOrNothingType,
                "display_name": "Status",
                "short_desc": "The order status",
                "desc": "The current status of the order",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "PAID"},
                    <AllowedValueInfo>{"value": "PENDING"},
                    <AllowedValueInfo>{"value": "REFUNDED"},
                ),
            },
            "total": {
                "type": FloatOrNothingType,
                "display_name": "Total",
                "short_desc": "The order total",
                "desc": "The total amount of the order",
                "example_value": 99.99,
            },
            "order_items": {
                "type": new ListDataType(new KeapOrderItemDataType(AutoHashOrNothingType), True),
                "display_name": "Order items",
                "short_desc": "The items in the order",
                "desc": "A list of line items included in the order",
            },
            "shipping_information": {
                "type": new KeapShippingInfoDataType(AutoHashOrNothingType),
                "display_name": "Shipping information",
                "short_desc": "Shipping details",
                "desc": "The shipping information for the order",
            },
            "creation_date": {
                "type": DateOrNothingType,
                "display_name": "Creation date",
                "short_desc": "When the order was created",
                "desc": "The timestamp when the order was created",
            },
            "modification_date": {
                "type": DateOrNothingType,
                "display_name": "Modification date",
                "short_desc": "When the order was last modified",
                "desc": "The timestamp when the order was last modified",
            },
            "currency_code": {
                "type": StringOrNothingType,
                "display_name": "Currency code",
                "short_desc": "The currency of the order",
                "desc": "The three-letter code of the currency of the amounts (ISO 4217)",
                "example_value": "USD",
            },
            "order_time": {
                "type": DateOrNothingType,
                "display_name": "Order time",
                "short_desc": "When the order was placed",
                "desc": "The date when the order was placed",
            },
            "creation_time": {
                "type": DateOrNothingType,
                "display_name": "Creation time",
                "short_desc": "When the order was created",
                "desc": "The timestamp when the order was created",
            },
            "modification_time": {
                "type": DateOrNothingType,
                "display_name": "Modification time",
                "short_desc": "When the order was last modified",
                "desc": "The timestamp when the order was last modified",
            },
        };
    }

    #! Creates the type
    constructor() {
        addQoreFields(Fields);
    }
}

} # namespace KeapDataProvider
