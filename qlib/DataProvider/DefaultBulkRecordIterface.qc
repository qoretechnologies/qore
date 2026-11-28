# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DefaultBulkRecordIterface class definition

/** DefaultBulkRecordIterface.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Default bulk record interface class for data providers that do not support bulk read APIs
public class DefaultBulkRecordInterface inherits AbstractDataProviderBulkRecordInterface {
    private {
        AbstractDataProviderRecordIterator i;
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param block_size the record block size to use
        @param i the iterator to use
        @param requires_result if set to @ref True, at least one record must be returned by the iterator; if no
        records are available, an exception is thrown when this parameter is set to @ref True
        @param max_records the maximum number of records to return; if set, an exception is thrown when the maximum
        number of records is exceeded
        @param limit an optional limit on the number of records to return
    */
    constructor(int block_size, AbstractDataProviderRecordIterator i, *bool requires_result, *int max_records,
            *int limit) : AbstractDataProviderBulkRecordInterface(block_size, requires_result, max_records, limit) {
        self.i = i;
    }

    #! Returns a hash of lists according to the block size
    /** Every field of a record of the block is a column, with one value for each record: a field that a record does
        not have is @ref nothing in its row.  A block is complete once it has \c block_size records of which one has
        a field, so records with no fields before it are rows of the block with no value; records with no fields at
        the end of the input have no column to give them and end the stream.

        @throw INVALID-ITERATOR the iterator is not pointing at a valid element

        @note This call moves the internal record pointer forward, therefore multiple calls of this methods will
        return different results as long as data is available
    */
    private *hash<string, list<auto>> getValueImpl() {
        hash<string, list<auto>> rv;
        int cnt = 0;
        while (i.next()) {
            hash<auto> rec = i.getValue();
            # a field the records before this one did not have is a column of its own, with no value for them
            foreach string key in (keys rec) {
                if (!rv.hasKey(key)) {
                    # issue #4457: make sure lists are "list<auto>" type
                    list<auto> column = ();
                    for (int row = 0; row < cnt; ++row) {
                        push column, NOTHING;
                    }
                    rv{key} = column;
                }
            }
            # issue #542: append each value as a single column cell; "+=" concatenates the elements of a
            # list value into the column and drops NOTHING entirely, either of which misaligns the block; a field
            # this record does not have has no value in its row, so every column has one cell per record
            foreach string key in (keys rv) {
                push rv{key}, rec{key};
            }
            # records with no fields have no column to give them in a hash of lists, and a block with no records
            # ends the stream: the block is only full once a record has a field, so that the records after a block
            # of empty records are read; the empty records before it are rows with no value (qore#7933)
            if (++cnt >= block_size && rv) {
                break;
            }
        }
        return rv;
    }
}
}
