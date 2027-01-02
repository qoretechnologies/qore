# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DefaultBulkRecordIterface class definition

/* DefaultBulkRecordIterface.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
        *hash<auto> pending_row;
        bool cut;
    }

    private bool hasPendingRow() {
        return cut;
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

    #! Returns the next block of records, of up to the block size
    /** Every field of a record of the block is a column, with one value for each record: a field that a record does
        not have is @ref nothing in its row.  A block whose records all have no fields is a
        @ref DataProviderShape::RowRecords "RowRecords" list of empty hashes, as a hash of lists with no columns cannot
        give the number of its records; the stream ends only when the iterator has no more records (see
        @ref dataprovider_bulk_empty_records).

        @return a hash-of-lists block, a list of empty hashes, or @ref nothing if there are no more records

        A block read advances the underlying record stream and needs no current record.

        @note This call moves the internal record pointer forward, therefore multiple calls of this methods will
        return different results as long as data is available

        @since %DataProvider 3.13
    */
    private *auto getShapedValueImpl() {
        list<hash<auto>> recs = ();
        int remaining = max_block_bytes ?? 0;
        cut = False;
        while (exists pending_row || i.next()) {
            hash<auto> row = exists pending_row ? (remove pending_row) : i.getValue();
            if (max_block_bytes) {
                int n = PayloadBlock::bytes(row);
                if (recs && n > remaining) {
                    pending_row = row;
                    cut = True;
                    break;
                }
                if (n >= remaining) {
                    push recs, row;
                    cut = True;
                    break;
                }
                remaining -= n;
            }
            push recs, row;
            if (recs.size() >= block_size) {
                break;
            }
        }
        if (!recs) {
            return;
        }
        # records with no fields have no column to give them in a hash of lists: they are kept as a list, so that
        # each of them is counted and the stream does not end at them (qore#7980)
        if (AbstractDataProcessor::hasOnlyEmptyRecords(recs)) {
            return recs;
        }
        # issue #542: each value is one cell of its column, also a list value and NOTHING, and a field that a
        # record does not have has no value in its row, so every column has one value for each record
        return AbstractDataProcessor::alignedRecordsToHashList(recs);
    }

    #! Returns a hash of lists according to the block size
    /** getShapedValue() does not call this method, as getShapedValueImpl() is implemented in this class; it returns
        the next block that has a field, as a block of records that all have no fields cannot be a hash of lists

        @return a hash-of-lists block or @ref nothing if there are no more records with fields

        A block read advances the underlying record stream and needs no current record.

        @note This call moves the internal record pointer forward, therefore multiple calls of this methods will
        return different results as long as data is available
    */
    private *hash<auto> getValueImpl() {
        while (*auto block = getShapedValueImpl()) {
            if (block.typeCode() == NT_HASH) {
                return block;
            }
        }
    }
}
}
