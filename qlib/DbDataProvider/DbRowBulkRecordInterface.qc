# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbRowBulkRecordInterface class definition

/** DbRowBulkRecordInterface.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DbDataProvider module
public namespace DbDataProvider {
#! Makes blocks of the rows that a row iterator still gives, after rows have been read from it
/** The iterator applies \c limit and \c max_records, with the rows already read, and releases its implicit transaction
    with the last row
*/
class DbRowBulkRecordInterface inherits DefaultBulkRecordInterface {
    #! Creates the object
    constructor(int block_size, AbstractDbRecordIterator i)
            # a row that was already read meets "requires_result"
            : DefaultBulkRecordInterface(block_size, i, i.requiresResult() && !i.getRecordCount(), i.getMaxRecords(),
                i.getLimit()) {
    }

    #! Returns the record description, if available
    *hash<string, AbstractDataField> getRecordType() {
        return i.getRecordType();
    }
}
}
