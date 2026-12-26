# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FreshBooksDataProvider module definition

/*  FreshBooksRecordIdDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FreshBooksDataProvider module
public namespace FreshBooksDataProvider {

#! The ID of a record in a request: an integer, or a string with the digits of one
/** The ID can be a string if it comes from a web form or from a language model; a string with anything but digits, or
    with more than 18 of them, is refused and never converted, as another record could have the resulting ID

    @since FreshBooksDataProvider 1.5
*/
public class FreshBooksRecordIdDataType inherits QoreIntDataType {
    #! Returns the ID if the value can be used
    /** @param value the value to assign to the type

        @return the ID as an integer

        @throw TYPE-VALUE-ERROR the value is neither an integer nor a string that has 1 to 18 digits and nothing else
    */
    auto acceptsValue(auto value) {
        if (value.typeCode() == NT_STRING) {
            string digits = trim(value);
            # up to 18 digits always fit into an integer
            if (digits !~ /^[0-9]{1,18}$/) {
                throw "TYPE-VALUE-ERROR", "the ID must be an integer or a string of 1 to 18 digits";
            }
            value = digits.toInt();
        }
        return QoreIntDataType::acceptsValue(value);
    }
}

} # namespace FreshBooksDataProvider
