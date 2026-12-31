# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KeapDataProvider module definition

/*  KeapTagAppliedDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! A contact that got a tag
/** @since KeapDataProvider 1.7
*/
public class KeapTagAppliedDataType inherits KeapContactDataType {
    public {
        #! Field definitions
        const AppliedFields = {
            "tag_id": {
                "type": SoftIntOrNothingType,
                "display_name": "Tag ID",
                "short_desc": "The ID of the applied tag",
                "desc": "The ID of the tag that was applied to the contact",
            },
            "applied_time": {
                "type": DateOrNothingType,
                "display_name": "Applied time",
                "short_desc": "When the tag was applied",
                "desc": "The timestamp when the tag was applied to the contact",
            },
        };
    }

    #! Creates the type
    constructor() {
        addQoreFields(AppliedFields);
    }
}

} # namespace KeapDataProvider
