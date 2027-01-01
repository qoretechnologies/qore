# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDataProviderBulkRecordInterface class definition

/* AbstractDataProviderBulkRecordInterface.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! Counts logical payload bytes and walks a shaped block without materializing its rows
class PayloadBlock {
    private {
        auto data;
        DataProviderShape shape;
        int rows;
        int pos = 0;
        *int next_bytes;
        list<auto> columns = ();
        int constants = 0;
    }

    constructor(auto data, DataProviderShape shape, int rows) {
        self.data = data;
        self.shape = shape;
        self.rows = rows;
        if (shape == DataProviderShape::RowRecords) {
            return;
        }
        if (shape == DataProviderShape::DataFrameBlock) {
            list<string> names = data.columnNames();
            list<string> types = data.dtypes();
            for (int i = 0; i < names.size(); ++i) {
                if (types[i] == "string" || types[i] == "auto") {
                    push columns, data.getColumn(names[i]);
                }
            }
        } else if (AbstractDataProcessor::isColumnarResult(data)) {
            foreach string field in (data.columnNames()) {
                push columns, data.getColumn(field);
            }
        } else {
            foreach auto col in (data.iterator()) {
                if (col.typeCode() == NT_LIST || col.typeCode() == NT_BUFFER) {
                    push columns, col;
                } else {
                    constants += PayloadBlock::bytes(col);
                }
            }
        }
    }

    static checkLimit(*int cap) {
        if (exists cap && cap <= 0) {
            throw "INVALID-BLOCK-SIZE", "max_block_bytes must be positive";
        }
    }

    static int bytes(auto v) {
        int n = 0;
        switch (v.typeCode()) {
            case NT_STRING: return strlen(v);
            case NT_BINARY: return v.size();
            case NT_HASH:
                foreach auto item in (v.iterator()) {
                    n += PayloadBlock::bytes(item);
                }
                break;
            case NT_LIST:
                foreach auto item in (v) {
                    n += PayloadBlock::bytes(item);
                }
                break;
            case NT_BUFFER: return PayloadBlock::bufferBytes(v, 0, v.size());
        }
        return n;
    }

    private static int bufferBytes(auto col, int start, int count) {
        return col.payloadBytes(start, count);
    }

    private int rowBytes(int i) {
        if (shape == DataProviderShape::RowRecords) {
            return PayloadBlock::bytes(rows > 1 && data.typeCode() == NT_LIST ? data[i] : data);
        }
        int n = constants;
        foreach auto col in (columns) {
            n += col.typeCode() == NT_BUFFER ? PayloadBlock::bufferBytes(col, i, 1)
                : PayloadBlock::bytes(col[i]);
        }
        return n;
    }

    int totalBytes() {
        int total = constants * rows;
        if (shape == DataProviderShape::RowRecords) {
            return PayloadBlock::bytes(data);
        }
        foreach auto col in (columns) {
            total += PayloadBlock::bytes(col);
        }
        return total;
    }

    bool more() {
        return pos < rows;
    }

    int position() {
        return pos;
    }

    auto take(*int cap) {
        int start = pos;
        if (cap) {
            int remaining = cap;
            while (pos < rows) {
                int n = next_bytes ?? rowBytes(pos);
                if (pos > start && n > remaining) {
                    next_bytes = n;
                    break;
                }
                next_bytes = NOTHING;
                ++pos;
                if (n >= remaining) {
                    break;
                }
                remaining -= n;
            }
        } else {
            pos = rows;
        }
        return !start && pos == rows ? data : PayloadBlock::slice(data, shape, start, pos - start);
    }

    #! Returns a shaped block for a contiguous range of rows
    static auto slice(auto rv, DataProviderShape shape, int start, int size) {
        switch (shape) {
            case DataProviderShape::HashOfLists:
                return AbstractDataProcessor::sliceColumnBlock(rv, start, size);
            case DataProviderShape::BufferColumns:
                if (AbstractDataProcessor::isColumnarResult(rv)) {
                    return cast<ColumnarResult>(rv).slice(offset: start, count: size);
                }
                return AbstractDataProcessor::sliceColumnBlock(rv, start, size);
            case DataProviderShape::DataFrameBlock:
                return rv.slice(start, size);
            case DataProviderShape::RowRecords:
                if (rv.typeCode() == NT_LIST) {
                    return size ? rv[start..(start + size - 1)] : ();
                }
                return size ? rv : NOTHING;
        }
        return rv;
    }

}

#! Defines the abstract class for data provider iterators; the destructor releases the iterator
public class AbstractDataProviderBulkRecordInterface {
    public {
        #! Record count
        int record_count = 0;

        #! Requires result
        bool requires_result;

        #! Max records
        *int max_records;

        #! Record limit
        *int limit;
    }

    private {
        #! The record block size
        int block_size;

        #! Valid flag
        bool valid = True;
        *int max_block_bytes;
        *PayloadBlock pending_block;
        bool final_block;
    }

    #! Limits subsequent blocks by the stored bytes of string and binary values
    /** Pass a positive byte count or @ref nothing to disable the limit. The record limit still applies.
        An oversized row is returned alone. A native source can fetch a larger block before it is sliced.
        A short slice can be followed by more data. Read until getShapedValue() returns @ref nothing.

        @throw INVALID-BLOCK-SIZE the byte count is zero or negative
    */
    setMaxBlockBytes(*int bytes) {
        PayloadBlock::checkLimit(bytes);
        max_block_bytes = bytes;
    }

    #! Returns the current byte limit, or @ref nothing when disabled
    *int getMaxBlockBytes() {
        return max_block_bytes;
    }

    #! True if a short physical block ended at the byte limit before the iterator ended
    private bool hasPendingRow() {
        return False;
    }

    private:internal auto takeSlice() {
        int start = pending_block.position();
        auto result = pending_block.take(max_block_bytes);
        record_count += pending_block.position() - start;
        if (!pending_block.more()) {
            remove pending_block;
            if (final_block) {
                markInvalid();
            }
        }
        return result;
    }

    #! Creates the object
    /** @param block_size the record block size for the iterator
        @param requires_result if set to @ref True, at least one record must be returned by the iterator; if no
        records are available, an exception is thrown when this parameter is set to @ref True
        @param max_records the maximum number of records to return; if set, an exception is thrown when the maximum
        number of records is exceeded
        @param limit an optional limit on the number of records to return

        @throw INVALID-BLOCK-SIZE a block_size is not positive

        @since DataProvider 3.3
    */
    constructor(int block_size, *bool requires_result, *int max_records, *int limit) {
        if (block_size <= 0) {
            throw "INVALID-BLOCK-SIZE", sprintf("block_size %d is invalid; the block size must be positive", block_size);
        }
        if (max_records && (block_size > (max_records + 1))) {
            block_size = max_records + 1;
        }
        if (limit) {
            if (max_records && (limit > max_records)) {
                throw "LIMIT-MAX-RECORDS-ARG-ERROR", sprintf("\"limit\" cannot be greater than \"max_records\" "
                    "(limit: %d, max_records: %d)", limit, max_records);
            }
            if (block_size > limit) {
                block_size = limit;
            }
        }
        self.block_size = block_size;
        self.requires_result = requires_result ?? False;
        self.max_records = max_records;
        self.limit = limit;
    }

    #! Returns the block size
    int getBlockSize() {
        return block_size;
    }

    #! Returns True if there are more records to return
    bool valid() {
        return valid;
    }

    #! Returns the 'requires_result' flag
    bool requiresResult() {
        return requires_result;
    }

    #! Returns the 'max_records' value
    *int getMaxRecords() {
        return max_records;
    }

    #! Returns the 'limit' value
    *int getLimit() {
        return limit;
    }

    #! Returns the number of records returned so far
    int getRecordCount() {
        return record_count;
    }

    #! Returns data in the iterator's native pipeline shape or no value if no more data is available
    /** @return a shaped record block according to the block size or @ref nothing if no more data is available

        @throw NO-DATA no data available to return and \c requires_result is set
        @throw MAX-RECORDS-EXCEEDED the maximum number of records has been exceeded as set by \c max_records

        @note
        - This call moves the internal record pointer forward, therefore multiple calls of this methods will
          return different results as long as data is available
        - A short read from getValueImpl() indicates that the final block is being delivered
        - This method may return a \c HashOfLists block, \c BufferColumns block, or \c DataFrameBlock value; a
          block whose records all have no fields is a \c RowRecords list of empty hashes, which is counted as one
          record for each hash in the record count, \c limit and \c max_records, and which does not end the stream
          (see @ref dataprovider_bulk_empty_records)
        - A byte cut can return a short block before the end. The stream ends with a short physical read, with the block that reaches \c limit, and with the exceptions above, and
          releases then what it holds, such as an implicit transaction.  If the number of records is exactly
          \c max_records and the last block is a full one, only the next call finds that there are no more records, so
          the stream does not end before that call

        @since DataProvider 3.5
    */
    *auto getShapedValue() {
        if (!valid) {
            return;
        }
        if (pending_block) {
            return takeSlice();
        }
        *auto rv = getShapedValueImpl();
        DataProviderShape shape = AbstractDataProcessor::detectShape(rv);
        int size = exists rv ? AbstractDataProcessor::shapeRecordCount(rv, shape) : 0;
        if (size) {
            if (limit && ((record_count + size) > limit)) {
                size = limit - record_count;
                rv = PayloadBlock::slice(rv, shape, 0, size);
            }
            if ((max_records > 0) && (record_count + size > max_records)) {
                record_count += size;
                # an error of the end of the stream follows this error in the exception
                on_exit markInvalid();
                throw "MAX-RECORDS-EXCEEDED", sprintf("The maximum number of records (%d) has been exceeded in the "
                    "record stream (%d records retrieved)", max_records, record_count);
            }
            if (max_block_bytes && size > 1 && !hasPendingRow()) {
                final_block = size < block_size || (limit && record_count + size >= limit);
                pending_block = new PayloadBlock(rv, shape, size);
                return takeSlice();
            }
            record_count += size;
        } else if (!record_count && requires_result) {
            # if we are required to return at least one result, return an empty block once
            on_exit markInvalid();
            throw "NO-DATA", "No data available to return from bulk iterator but the 'requires_result' flag is set";
        }
        # the block that reaches the limit is the last one also if it is a full block (qore#10446)
        if ((size < block_size && !hasPendingRow()) || (limit && record_count >= limit)) {
            markInvalid();
            if (!size) {
                return;
            }
        }
        return rv;
    }

    #! Returns a hash of lists (or constant values) or no value if no more data is available
    /** @return a hash of lists (or constant values) according to the block size or @ref nothing if no more data is
        available

        @throw NO-DATA no data available to return and \c requires_result is set
        @throw MAX-RECORDS-EXCEEDED the maximum number of records has been exceeded as set by \c max_records

        @note
        - This is the compatibility accessor.  Use getShapedValue() when a consumer can preserve pipeline shapes
          such as \c BufferColumns or \c DataFrameBlock.
        - This call moves the internal record pointer forward, therefore multiple calls of this methods will
          return different results as long as data is available
        - A short read from getValueImpl() indicates that the final block is being delivered
        - The first hash key must be assigned to a list and cannot be assigned to a constant value
        - A block whose records all have no fields cannot be a hash of lists: this method returns the next block
          after it instead (the records are counted in the record count); use getShapedValue() or
          getRecordIterator() to get such records (see @ref dataprovider_bulk_empty_records)
    */
    *hash<auto> getValue() {
        while (True) {
            *auto rv = getShapedValue();
            if (!exists rv) {
                return;
            }
            # a block of records with no fields has no hash-of-lists form; the records after it are read (qore#7980)
            if (AbstractDataProcessor::hasOnlyEmptyRecords(rv)) {
                continue;
            }
            return AbstractDataProviderBulkRecordInterface::toHashList(rv);
        }
    }

    #! Returns a block given by getShapedValue() as a hash of lists
    /** @param block a block given by getShapedValue()

        @return the block as a hash of lists; a \c RowRecords list of records is aligned: a field that a record does
        not have is @ref nothing in its row; a list of records that all have no fields gives an empty hash, as a
        hash of lists with no columns cannot give the number of its records (see
        @ref dataprovider_bulk_empty_records)

        @throw PROCESSOR-SHAPE-ERROR a value of a \c RowRecords list is not a hash

        @since DataProvider 3.13
    */
    static hash<auto> toHashList(auto block) {
        DataProviderShape shape = AbstractDataProcessor::detectShape(block);
        switch (shape) {
            case DataProviderShape::HashOfLists:
                return block;
            case DataProviderShape::BufferColumns:
                if (AbstractDataProcessor::isColumnarResult(block)) {
                    # NOTE: toMaterializedColumnHash() must be used here, not toColumnHash();
                    # it is the only accessor that reconstructs temporal columns as list<date>
                    # from the columnar schema.  toColumnHash() returns the raw buffers, which
                    # turns date and timestamp columns into int64 epoch microsecond values.
                    # This mirrors AbstractDataProcessor::convertShape() for the same conversion
                    return AbstractDataProcessor::bufferColumnsToHashList(block.toMaterializedColumnHash());
                }
                return AbstractDataProcessor::bufferColumnsToHashList(block);
            case DataProviderShape::DataFrameBlock:
                return AbstractDataProcessor::bufferColumnsToHashList(block.toColumnHash());
            case DataProviderShape::RowRecords:
                # records may have different fields; every column has one value for each record (qore#7933)
                if (block.typeCode() == NT_LIST) {
                    return AbstractDataProcessor::alignedRecordsToHashList(block);
                }
                return AbstractDataProcessor::alignedRecordsToHashList((block,));
        }
        throw "PROCESSOR-SHAPE-ERROR", sprintf("unsupported data provider shape %s",
            AbstractDataProcessor::shapeName(shape));
    }

    #! Returns the native pipeline shape produced by getShapedValue()
    /** @return the native pipeline shape produced by getShapedValue()

        @since DataProvider 3.5
    */
    DataProviderShape getValueShape() {
        return getValueShapeImpl();
    }

    #! Returns a standard record iterator for this bulk iterator
    /** @return a standard record iterator for this bulk iterator
    */
    AbstractDataProviderRecordIterator<hash<auto>> getRecordIterator() {
        return new DataProviderBulkRecordIterator(self);
    }

    #! Returns the record description, if available
    /** This base class method returns @ref nothing; reimplement in subclasses to provide a record type
    */
    *hash<string, AbstractDataField> getRecordType() {
    }

    #! Called when the iterator is marked as invalid
    private markInvalid() {
        valid = False;
    }

    #! Returns the native pipeline shape produced by getShapedValueImpl()
    /** This base class method returns @ref DataProvider::DataProviderShape::HashOfLists "HashOfLists"; reimplement
        in subclasses to advertise a more specific native bulk shape.
    */
    private DataProviderShape getValueShapeImpl() {
        return DataProviderShape::HashOfLists;
    }

    #! Returns a shaped record block in the iterator's native pipeline shape
    /** This base class method bridges to getValueImpl() for compatibility.

        A reimplementation returns a block whose records all have no fields as a
        @ref DataProviderShape::RowRecords "RowRecords" list of empty hashes, which keeps one value for each record;
        a block with no records ends the stream (see @ref dataprovider_bulk_empty_records)
    */
    private *auto getShapedValueImpl() {
        return getValueImpl();
    }

    #! Returns a hash of lists (or constant values) according to the block size
    /** @return a hash of lists (or constant values) according to the block size; returning @ref nothing or a hash
        where the first value is an empty list (or @ref nothing) indicates that there are no more records to return

        A block read advances the underlying record stream and needs no current record.

        @note
        - This call moves the internal record pointer forward, therefore multiple calls of this methods will
          return different results as long as data is available
        - The first hash key must be assigned to a list and cannot be assigned to a constant value
    */
    abstract private *hash<auto> getValueImpl();
}
}
