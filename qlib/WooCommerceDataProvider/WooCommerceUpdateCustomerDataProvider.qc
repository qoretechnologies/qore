# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore WooCommerceDataProvider module definition

/*  WooCommerceUpdateCustomerDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Request type for updating a customer
public class WooCommerceUpdateCustomerRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "id": {
                "display_name": "Customer ID",
                "type": IntType,
                "desc": "The unique identifier for the customer to update",
                "required": True,
                "example_value": 25,
                "ref_data": "customers",
            },
            "email": {
                "display_name": "Email",
                "type": StringOrNothingType,
                "desc": "The customer's email address",
                "example_value": "john.doe@example.com",
            },
            "first_name": {
                "display_name": "First name",
                "type": StringOrNothingType,
                "desc": "The customer's first name",
                "example_value": "John",
            },
            "last_name": {
                "display_name": "Last name",
                "type": StringOrNothingType,
                "desc": "The customer's last name",
                "example_value": "Doe",
            },
            "billing": {
                "display_name": "Billing",
                "type": new WooCommerceBillingAddressDataType(AutoHashOrNothingType),
                "desc": "Billing address data",
            },
            "shipping": {
                "display_name": "Shipping",
                "type": new WooCommerceShippingAddressDataType(AutoHashOrNothingType),
                "desc": "Shipping address data",
            },
            "username": {
                "display_name": "Username",
                "type": StringOrNothingType,
                "desc": "The customer's login username",
                "example_value": "john.doe",
            },
            "password": {
                "display_name": "Password",
                "type": StringOrNothingType,
                "desc": "The customer's password",
            },
            "meta_data": {
                "display_name": "Meta data",
                "type": new ListDataType("MetaData", new WooCommerceMetaDataType(), True),
                "desc": "List of metadata key-value pairs",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Data provider for updating a WooCommerce customer
public class WooCommerceUpdateCustomerDataProvider inherits WooCommerceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "update",
            "desc": "Updates an existing WooCommerce customer",
            "type": "WooCommerceUpdateCustomerDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        const WooCommerceUpdateCustomerRequestDataType RequestType = new WooCommerceUpdateCustomerRequestDataType();

        #! Response type
        const WooCommerceCustomerDataType ResponseType = new WooCommerceCustomerDataType();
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
        return "update";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Updates an existing WooCommerce customer";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        int id = remove req.id;
        return doPut(sprintf("customers/%d", id), {} + req);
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
