# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore WooCommerceDataProvider module definition

/*  WooCommerceUpdateCategoryDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Request type for updating a category
public class WooCommerceUpdateCategoryRequestDataType inherits HashDataType {
    public {
        const Fields = {
            "id": {
                "display_name": "Category ID",
                "type": IntType,
                "desc": "The unique identifier for the category to update",
                "required": True,
                "example_value": 15,
                "ref_data": "categories",
            },
            "name": {
                "display_name": "Name",
                "type": StringOrNothingType,
                "desc": "The category name",
                "example_value": "Clothing",
            },
            "slug": {
                "display_name": "Slug",
                "type": StringOrNothingType,
                "desc": "The category URL slug",
                "example_value": "clothing",
            },
            "parent": {
                "display_name": "Parent",
                "type": IntOrNothingType,
                "desc": "The parent category ID",
                "example_value": 0,
                "ref_data": "categories",
            },
            "description": {
                "display_name": "Description",
                "type": StringOrNothingType,
                "desc": "The category description",
                "example_value": "All clothing items",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Data provider for updating a product category
public class WooCommerceUpdateCategoryDataProvider inherits WooCommerceDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "update-category",
            "desc": "Updates a WooCommerce product category",
            "type": "WooCommerceUpdateCategoryDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Request type
        const WooCommerceUpdateCategoryRequestDataType RequestType = new WooCommerceUpdateCategoryRequestDataType();

        #! Response type
        const WooCommerceCategoryDataType ResponseType = new WooCommerceCategoryDataType();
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
        return "update-category";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Updates a WooCommerce product category";
    }

    #! Makes a request and returns the response
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        int id = remove req.id;
        return doPut(sprintf("products/categories/%d", id), {} + req);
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
