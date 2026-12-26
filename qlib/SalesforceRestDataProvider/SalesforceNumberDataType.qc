# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SalesforceRestRecordIterator class definition

/** SalesforceNumberDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the SalesforceRestDataProvider module
public namespace SalesforceRestDataProvider {
#! The data type of the Salesforce field types \c currency, \c double and \c percent
/** The type is a soft float that keeps a number with more digits than a float has: such a number, or a string with
    it, is not rounded but stays an integer or an arbitrary-precision number, so that a query or a record has the
    value that was given
*/
public class SalesforceNumberDataType inherits QoreDataType {
    #! Creates the type
    /** @param type the soft float type to use
        @param options the options of the type
    */
    constructor(Type type, *hash<auto> options) : QoreDataType(type, options) {
    }

    #! Returns the value if it can be assigned to the type
    /** @param value the value to assign to the type

        @return the value as a float, or as an integer or an arbitrary-precision number if a float cannot hold its
        digits

        @throw TYPE-VALUE-ERROR the value cannot be assigned to the type
    */
    auto acceptsValue(auto value) {
        return DataProvider::getUnroundedValue(value, QoreDataType::acceptsValue(value));
    }
}
}
