# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KeapDataProvider module definition

/*  KeapUserRefDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! The user of a Keap record
/** @since KeapDataProvider 1.7
*/
public class KeapUserRefDataType inherits HashDataType {
    public {
        #! Field definitions
        const Fields = {
            "id": {
                "type": SoftIntOrNothingType,
                "display_name": "User ID",
                "short_desc": "The user ID",
                "desc": "The unique identifier of the user",
            },
            "given_name": {
                "type": StringOrNothingType,
                "display_name": "First name",
                "short_desc": "The user's first name",
                "desc": "The given (first) name of the user",
                "example_value": "John",
            },
            "family_name": {
                "type": StringOrNothingType,
                "display_name": "Last name",
                "short_desc": "The user's last name",
                "desc": "The family (last) name of the user",
                "example_value": "Doe",
            },
            "email_address": {
                "type": StringOrNothingType,
                "display_name": "Email address",
                "short_desc": "The user's email address",
                "desc": "The email address of the user",
                "example_value": "john@example.com",
            },
        };
    }

    #! Creates the type with a base type (for optional fields)
    constructor(Type base_type) : HashDataType(base_type, "KeapUserRefDataType") {
        addQoreFields(Fields);
    }
}

} # namespace KeapDataProvider
