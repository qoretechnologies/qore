# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file BitlyCreateCustomBitlinkDataProvider.qc Bitly create custom bitlink action

/*  BitlyCreateCustomBitlinkDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the BitlyDataProvider module
public namespace BitlyDataProvider {

#! Request type for creating a custom bitlink
public class BitlyCreateCustomBitlinkRequestDataType inherits HashDataType {
    public {
        #! Field definitions for creating a custom bitlink
        const Fields = {
            "custom_bitlink": {
                "type": StringType,
                "display_name": "Custom bitlink",
                "short_desc": "The custom back-half URL",
                "desc": "The custom bitlink to create (e.g., `mydom.ain/custom-slug`)",
                "required": True,
                "example_value": "bit.ly/my-custom-link",
            },
            "bitlink_id": {
                "type": StringType,
                "display_name": "Bitlink ID",
                "short_desc": "Existing bitlink to customize",
                "desc": "The ID of the existing bitlink to add a custom back-half to",
                "required": True,
                "ref_data": "bitlinks",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Response type for creating a custom bitlink
public class BitlyCustomBitlinkDataType inherits HashDataType {
    public {
        #! Field definitions for a custom bitlink response
        const Fields = {
            "custom_bitlink": {
                "type": StringType,
                "display_name": "Custom bitlink",
                "short_desc": "The custom back-half URL",
                "desc": "The custom bitlink URL (e.g., `mydom.ain/custom-slug`)",
            },
            "bitlink": {
                "type": new BitlyBitlinkDataType().getOrNothingType(),
                "display_name": "Bitlink",
                "short_desc": "Associated bitlink details",
                "desc": "The underlying bitlink object associated with the custom bitlink",
            },
            "bitlink_history": {
                "type": SoftAutoListOrNothingType,
                "display_name": "Bitlink history",
                "short_desc": "Historical bitlink associations",
                "desc": "History of bitlinks previously associated with this custom bitlink",
            },
        };
    }

    constructor() {
        addQoreFields(Fields);
    }
}

#! Bitly create custom bitlink action data provider
public class BitlyCreateCustomBitlinkDataProvider inherits BitlyDataProviderBase {
    public {
        const ProviderInfo = <DataProviderInfo>{
            "name": "create-custom",
            "desc": "Add a custom back-half to an existing bitlink",
            "type": "BitlyCreateCustomBitlinkDataProvider",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        const ConstructorOptions = BaseConstructorOptions;
    }

    constructor(RestClientIo::RestClientIo rest) : BitlyDataProviderBase(rest) {
    }

    string getName() {
        return "create-custom";
    }

    *string getDesc() {
        return "Add a custom back-half to an existing bitlink";
    }

    private *AbstractDataProviderType getRequestTypeImpl() {
        return new BitlyCreateCustomBitlinkRequestDataType();
    }

    private *AbstractDataProviderType getResponseTypeImpl() {
        return new BitlyCustomBitlinkDataType();
    }

    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        return doPost("custom_bitlinks", req);
    }

    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace BitlyDataProvider
