# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDataProviderBulkOperation class definition

/** AbstractDataProviderBulkOperation.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! Abstract bulk data operation class
public class AbstractDataProviderBulkOperation {
    public {
        #! Default record block size for bulk operations
        const DefaultBlockSize = 1000;
    }

    private {
        #! The data provider
        AbstractDataProvider provider;

        #! The operation name
        string opname;

        #! Block size
        int block_size;

        #! Record buffer
        /** A hash of lists with one value for each buffered record in every column; records with no fields that are
            buffered when it has no columns are counted in \c buf_rows only
        */
        hash<auto> buf;

        #! The number of records in the buffer
        /** @since DataProvider 3.13
        */
        int buf_rows = 0;

        #! "constant" record values; must be equal in all calls to queueData
        hash<auto> cval;

        #! "constant" record value keys
        list<string> cval_keys;

        #! record count
        int record_count = 0;
    }

    #! Creates the object
    constructor(AbstractDataProvider provider, string opname, int block_size = DefaultBlockSize) {
        self.provider = provider;
        self.opname = opname;
        self.block_size = block_size;
    }

    #! Commits data written to the data provider
    /** Has no effect if the data provider does not support transaction management
    */
    commit() {
        provider.commit();
    }

    #! Rolls back data written to the data provider
    /** Has no effect if the data provider does not support transaction management
    */
    rollback() {
        provider.rollback();
    }

    #! Queues data in the buffer
    /** @param recs a record or a hash-of-lists block of records; a hash with no list or buffer value is one record,
        and a hash with no fields is one record with no fields

        A field that the records queued so far do not have, or that \a recs does not have, has no value
        (@ref nothing) in the rows of the records that lack it, so every column of the buffer has one value for each
        record queued.  A record with no fields is written as the per-record API writes it when the buffer has no
        columns (see @ref dataprovider_bulk_empty_records)
    */
    queueData(hash<auto> recs) {
        # a hash with no fields is one record with no fields, as for the per-record API (qore#7980)
        if (!recs) {
            queueEmptyRecords(1);
            return;
        }

        # prepare buffer hash if necessary
        if (!buf) {
            setupInitialRecord(recs);
        }

        # remove constant args
        if (cval_keys) {
            recs -= cval_keys;
        }
        if (!recs) {
            return;
        }

        # a hash with no list or buffer value is one record, and each of its values is one cell of its column, also
        # a field with no value (qore#7933)
        int rows = 1;
        foreach auto value in (recs.iterator()) {
            int type = value.typeCode();
            if (type == NT_LIST || type == NT_BUFFER) {
                rows = AbstractDataProcessor::validateShapeRecordCount(recs, DataProviderShape::HashOfLists);
                break;
            }
        }

        # if we are working with bulk data where the record count would cause the buffer limit to be exceeded
        int offset = 0;
        while (True) {
            int cs = getBufferedRecordCount();
            if (((rows - offset) + cs) < block_size) {
                break;
            }
            int ns = block_size - cs;
            # add on records until we get to the block size
            appendToBuffer(recs, offset, ns);
            offset += ns;
            flushIntern();
        }

        # add record data to block buffer
        if (offset < rows) {
            appendToBuffer(recs, offset, rows - offset);
        }
        # return if nothing needs to be flushed
        if (getBufferedRecordCount() < block_size) {
            return;
        }
        # flush buffered record data
        flushIntern();
    }

    #! Queues data in the buffer
    /** @param recs the records to queue; a field that a record does not have has no value (@ref nothing) in its
        row, and records with no fields are written as with queueData(hash<auto>)
    */
    queueData(list<hash<auto>> recs) {
        if (!recs) {
            return;
        }
        # records with no fields have no hash-of-lists form; each is one record (qore#7980)
        if (AbstractDataProcessor::hasOnlyEmptyRecords(recs)) {
            queueEmptyRecords(recs.size());
            return;
        }
        # each value is one cell of its column, and every column has one value for each record (qore#7933)
        queueData(AbstractDataProcessor::alignedRecordsToHashList(recs));
    }

    #! Queues shaped bulk data in the buffer
    /** @param recs a shaped record block; \c BufferColumns and \c DataFrameBlock values are converted to
        hash-of-lists compatibility form before they are buffered

        @since DataProvider 3.5
    */
    queueData(auto recs) {
        DataProviderShape shape = AbstractDataProcessor::detectShape(recs);
        if (shape == DataProviderShape::RowRecords) {
            switch (recs.typeCode()) {
                case NT_HASH: {
                    hash<auto> rec = recs;
                    queueData(rec);
                    return;
                }
                case NT_LIST: {
                    if (!recs) {
                        return;
                    }
                    # a list of records, which may have different fields, or a block of records with no fields given
                    # by a bulk reader (qore#7980)
                    if (AbstractDataProcessor::hasOnlyEmptyRecords(recs)) {
                        queueEmptyRecords(recs.size());
                    } else {
                        queueData(AbstractDataProcessor::alignedRecordsToHashList(recs));
                    }
                    return;
                }
            }
        }
        list<auto> converted = AbstractDataProcessor::convertShape(recs, shape, DataProviderShape::HashOfLists);
        if (!converted) {
            return;
        }
        hash<auto> h = converted[0];
        queueData(h);
    }

    #! Flushes any remaining batched data to the provider
    /** This method should always be called before committing the transaction (for data providers that support
        transaction management) or destroying the object

        @par Example:
        @code{.py}
# single commit and rollback
on_success prov.commit();
on_error prov.rollback();
{
# each operation needs to be flushed or discarded individually
on_success {
    op1.flush();
    op2.flush();
}
on_error {
    op1.discard();
    op2.discard();
}

# data is queued and flushed automatically when the buffer is full
map op1.queueData($1), data1.iterator();
map op2.queueData($1), data2.iterator();
}
        @endcode

        @note
        - flush() or discard() needs to be executed individually for each bulk operation object

        @see
        - queueData()
        - discard()
    */
    flush() {
        if (buf_rows) {
            flushIntern();
        }
    }

    #! Discards any buffered batched data
    /** This method should be called before destroying the object if an error occurs

        @par Example:
        @code{.py}
# single commit and rollback
on_success prov.commit();
on_error prov.rollback();
{
# each operation needs to be flushed or discarded individually
on_success {
    op1.flush();
    op2.flush();
}
on_error {
    op1.discard();
    op2.discard();
}

# data is queued and flushed automatically when the buffer is full
map op1.queueData($1), data1.iterator();
map op2.queueData($1), data2.iterator();
}
        @endcode

        @note
        - flush() or discard() needs to be executed individually for each bulk operation object

        @see
        - queueData()
        - flush()
    */
    discard() {
        delete buf;
        buf_rows = 0;
    }

    #! Returns the record count
    int getRecordCount() {
        return record_count;
    }

    #! flushes queued data to the database
    abstract private flushImpl();

    #! Writes records with no fields that were buffered when the buffer had no columns
    /** A hash of lists with no columns cannot give the number of its records, so flushImpl() is not called for such
        records.  This base class method creates them with
        @ref AbstractDataProvider::createRecordsBulk(list<auto>, *hash<auto>) "AbstractDataProvider::createRecordsBulk()"
        given a list of empty hashes, which creates each of them as
        @ref AbstractDataProvider::createRecord() "AbstractDataProvider::createRecord()" does; reimplement it in a
        subclass that performs another operation (see @ref dataprovider_bulk_empty_records)

        @param count the number of records with no fields to write

        @since DataProvider 3.13
    */
    private flushEmptyRecordsImpl(int count) {
        provider.createRecordsBulk(AbstractDataProcessor::repeatValue({}, count));
    }

    #! Flushes queued data to the provider
    private flushIntern() {
        int bs = buf_rows;
        if (buf) {
            # flush data to the provider; implemented in subclasses
            flushImpl();
        } else {
            # records with no fields only (qore#7980)
            flushEmptyRecordsImpl(bs);
        }
        # update record count
        record_count += bs;
        provider.info("%s (%s): %d record%s flushed (total %d)", provider.getName(), opname, bs, bs == 1 ? "" : "s",
            record_count);
        # reset internal buffer
        map buf.$1 = (), keys buf;
        buf_rows = 0;
    }

    #! Returns the number of records in the buffer
    private int getBufferedRecordCount() {
        return buf_rows;
    }

    #! Queues records with no fields
    /** Each record has no value (@ref nothing) in each column of the buffer; when the buffer has no columns, the
        records are counted only and are written by flushEmptyRecordsImpl()

        @param count the number of records with no fields to queue
    */
    private queueEmptyRecords(int count) {
        int limit = block_size > 0 ? block_size : 1;
        while (count > 0) {
            int ns = min(count, limit - buf_rows);
            foreach string key in (keys buf) {
                for (int row = 0; row < ns; ++row) {
                    push buf{key}, NOTHING;
                }
            }
            buf_rows += ns;
            count -= ns;
            if (buf_rows >= limit) {
                flushIntern();
            }
        }
    }

    #! Appends \a count records of \a recs from row \a offset to the buffer
    /** A field that the buffer does not have yet has no value in the rows already buffered, and a field of the
        buffer that \a recs does not have has no value in the rows appended, so that every column of the buffer
        has one value for each record; a scalar value of a block is the value of each of its records

        @param recs the records to append
        @param offset the first record to append
        @param count the number of records to append
    */
    private appendToBuffer(hash<auto> recs, int offset, int count) {
        int cs = getBufferedRecordCount();
        foreach string key in (keys recs) {
            if (!buf.hasKey(key)) {
                list<auto> column = ();
                buf{key} = column;
            }
            # a column that the buffered records do not all have a value in, also records with no fields that were
            # buffered before the buffer had columns, has no value in their rows (qore#7980)
            while (buf{key}.size() < cs) {
                push buf{key}, NOTHING;
            }
        }
        foreach string key in (keys buf) {
            if (!recs.hasKey(key)) {
                for (int row = 0; row < count; ++row) {
                    push buf{key}, NOTHING;
                }
                continue;
            }
            auto value = recs{key};
            int type = value.typeCode();
            if (type == NT_BUFFER) {
                value = value.toList();
                type = NT_LIST;
            }
            if (type == NT_LIST) {
                for (int row = offset; row < (offset + count); ++row) {
                    push buf{key}, value[row];
                }
            } else {
                # a single record's value, or a value for each record of a block
                for (int row = 0; row < count; ++row) {
                    push buf{key}, value;
                }
            }
        }
        buf_rows += count;
    }

    #! sets up the block buffer given the initial template hash of lists for inserting
    private setupInitialRecord(hash<auto> recs) {
        # ensure we have at least one list of columns values
        bool has_list;
        foreach auto val in (recs.iterator()) {
            if (val.typeCode() == NT_LIST) {
                has_list = True;
                break;
            }
        }

        # do not include constant values in the template record
        if (has_list) {
            cval = map {$1.key: remove recs{$1.key}}, recs.pairIterator(), $1.value.typeCode() != NT_LIST;
            if (cval) {
                cval_keys = keys cval;
            }
        }

        buf = map {$1: ()}, keys recs;
    }
}
}
