# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KeapDataProvider module definition

/*  KeapCurrencyValueDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! An amount of money as Keap gives it
/** @since KeapDataProvider 1.7
*/
public class KeapCurrencyValueDataType inherits HashDataType {
    public {
        #! Field definitions
        const Fields = {
            "amount": {
                "type": IntOrNothingType,
                "display_name": "Amount",
                "short_desc": "The amount in the smallest unit",
                "desc": "The amount in the smallest unit of the currency, for example in cents",
                "example_value": 2999,
            },
            "currency_code": {
                "type": StringOrNothingType,
                "display_name": "Currency code",
                "short_desc": "The currency of the amount",
                "desc": "The three-letter code of the currency (ISO 4217)",
                "example_value": "USD",
            },
            "formatted_amount": {
                "type": StringOrNothingType,
                "display_name": "Formatted amount",
                "short_desc": "The amount as text",
                "desc": "The amount as Keap writes it, with the currency",
                "example_value": "$29.99",
            },
        };
    }

    #! Creates the type with a base type (for optional fields)
    constructor(Type base_type) : HashDataType(base_type, "KeapCurrencyValueDataType") {
        addQoreFields(Fields);
    }
}

} # namespace KeapDataProvider
