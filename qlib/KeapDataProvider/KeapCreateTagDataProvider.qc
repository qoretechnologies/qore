# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file KeapCreateTagDataProvider.qc Keap create tag action data provider

/*  KeapCreateTagDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Request type for creating a tag
public class KeapCreateTagRequestDataType inherits HashDataType {
    private {
        const Fields = {
            "name": {
                "type": StringType,
                "display_name": "Tag name",
                "short_desc": "The tag name",
                "desc": "The name of the tag to create",
                "required": True,
                "example_value": "VIP Customer",
            },
            "description": {
                "type": StringOrNothingType,
                "display_name": "Description",
                "short_desc": "The tag description",
                "desc": "A description of the tag",
            },
            "category_id": {
                "type": IntOrNothingType,
                "display_name": "Category ID",
                "short_desc": "The tag category ID",
                "desc": "The ID of the category to assign the tag to",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Keap create tag action data provider
public class KeapCreateTagDataProvider inherits KeapDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "create",
            "desc": "Create a new tag in Keap",
            "type": "KeapCreateTagDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        const ConstructorOptions = BaseConstructorOptions;
    }

    constructor(KeapRestClient::KeapRestClientIo rest) : KeapDataProviderBase(rest) {
    }

    string getName() {
        return "create";
    }

    *string getDesc() {
        return "Create a new tag in Keap";
    }

    private *AbstractDataProviderType getRequestTypeImpl() {
        return new KeapCreateTagRequestDataType();
    }

    private *AbstractDataProviderType getResponseTypeImpl() {
        return new KeapTagDataType();
    }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        *int category_id = remove req.category_id;
        if (category_id) {
            req.category = {"id": string(category_id)};
        }
        return KeapRecords::read("tags", doPost("tags", req));
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace KeapDataProvider
