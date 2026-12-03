# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore InstantlyDataProvider module definition

/*  InstantlyBlockListEntryDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the InstantlyDataProvider module
public namespace InstantlyDataProvider {

#! Instantly block list entry data type
public class InstantlyBlockListEntryDataType inherits HashDataType {
    public {
        const Fields = {
            "id": {
                "display_name": "Entry ID",
                "short_desc": "Entry UUID",
                "type": StringOrNothingType,
                "desc": "The unique identifier (UUID) of the block list entry",
            },
            "bl_value": {
                "display_name": "Block List Value",
                "short_desc": "Blocked email/domain",
                "type": StringType,
                "desc": "The blocked email address or domain",
                "required": True,
            },
            "is_domain": {
                "display_name": "Is Domain",
                "short_desc": "Whether it blocks an entire domain",
                "type": BoolOrNothingType,
                "desc": "Indicates whether the entry blocks an entire domain",
            },
            "organization_id": {
                "display_name": "Organization ID",
                "short_desc": "Organization UUID",
                "type": StringOrNothingType,
                "desc": "The organization ID this entry belongs to",
            },
            "timestamp_created": {
                "display_name": "Created at",
                "short_desc": "Entry creation time",
                "type": DateOrNothingType,
                "desc": "The read-only creation time returned by Instantly in timestamp_created",
            },
            "created_at": {
                "display_name": "Created at (alternate field)",
                "short_desc": "Optional created_at response field",
                "type": DateOrNothingType,
                "desc": "The value of created_at when a response supplies that field. "
                    "Use timestamp_created for the documented block-list entry creation time",
            },
        };
    }

    #! Creates the object
    constructor() {
        addQoreFields(Fields);
    }
}

} # namespace InstantlyDataProvider
