# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ShipStationDataProvider module definition

/*  ShipStationTagDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ShipStationDataProvider module
public namespace ShipStationDataProvider {

#! ShipStation tag data type
public class ShipStationTagDataType inherits HashDataType {
    #! Creates the object
    constructor() : HashDataType("ShipStationTag") {
        addQoreFields({
            "tagId": {
                "display_name": "Tag ID",
                "short_desc": "Unique identifier for the tag",
                "type": SoftIntType,
                "desc": "The unique numeric identifier for the tag",
            },
            "name": {
                "display_name": "Name",
                "short_desc": "Tag name",
                "type": SoftStringOrNothingType,
                "desc": "The tag name",
            },
            "color": {
                "display_name": "Color",
                "short_desc": "Tag color",
                "type": SoftStringOrNothingType,
                "desc": "The tag color code",
            },
        });
        # a reply can have fields that the type does not name: ShipStation can add one at any time
        setDefaultOtherFieldType(AbstractDataProviderType::get(AutoType));
    }
}

} # namespace ShipStationDataProvider
