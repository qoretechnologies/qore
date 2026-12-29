# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDbRecordIterator class definition

/** AbstractDbRecordIterator.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! Defines the record iterator class for Table-based iterators
public class AbstractDbRecordIterator inherits AbstractDataProviderRecordIterator<hash<auto>> {
    private:internal {
        # the statement being iterated; private:internal, as a subclass that restricted code declares over a table
        # that it was lent would read it, and the statement of the table's connection runs any SQL (qore#8977)
        AbstractSQLStatement stmt;
    }

    private {
        # SQLite table fields to convert on read, also when the iterator hands off its statement
        *hash<string, int> sqlite_fields;
        *hash<DataProviderExpression> sqlite_condition;

        #! release the transaction with a rollback in the destructor?
        bool release_transaction;

        #! True once the statement has returned its last row
        /** the iterator then stays at the end: calling next() on an exhausted SQL statement would execute the
            query again, which acquires a new transaction lock after the one acquired for this iterator has
            already been released
        */
        bool done;

        #! The last record, if the transaction was released when it was read
        *hash<auto> last_record;

        #! The description of the columns, saved when the transaction was released
        *hash<auto> record_desc;
    }

    #! creates the iterator
    /** @param release_transaction release the transaction with a rollback in the destructor?
        @param stmt the SQL statement to iterate
        @param search_options search options
    */
    constructor(bool release_transaction, AbstractSQLStatement stmt, *hash<auto> search_options)
            : AbstractDataProviderRecordIterator(search_options.requires_result,
                search_options.max_records, search_options.limit) {
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        self.release_transaction = release_transaction;
        self.stmt = stmt;
    }

    #! Rolls back the transaction autoomatically if applicable
    /** Rolls back the transaction if a transaction lock was acquired in the constructor and keepTransactionLock()
        was not called
    */
    destructor() {
        if (release_transaction) {
            stmt.rollback();
        }
    }

    #! Returns @ref True if the iterator is valid
    /**
        @return @ref True if the iterator is valid
    */
    bool valid() {
        # the statement has no current record after its end
        if (done) {
            return exists last_record;
        }
        return stmt ? stmt.valid() : False;
    }

    #! Returns a single record if the iterator is valid
    /** @throw INVALID-ITERATOR the iterator is not pointing at a valid element
    */
    hash<auto> getValue() {
        if (!stmt) {
            throw "INVALID-ITERATOR", "This object was invalidated when a bulk iterator was created from it";
        }
        if (exists last_record) {
            return last_record;
        }
        if (done) {
            # reading the statement after its end would start a new transaction
            throw "INVALID-ITERATOR", "This object has no current record as the search has ended";
        }
        if (!sqlite_fields) {
            return stmt.getValue();
        }
        hash<auto> row = stmt.getValue();
        foreach string field in (keys sqlite_fields) {
            if (exists row{field}) {
                row{field} = DbTableReadHelper::sqliteValue(sqlite_fields{field}, row{field});
            }
        }
        return row;
    }

    #! Ensures that no rollback is performed when the object is destroyed
    /** Call this method before the last record is read: the search then keeps its transaction, which is otherwise
        released with the last record that it returns
    */
    keepTransactionLock() {
        release_transaction = False;
    }

    #! Returns the record description, if available
    /** @return the record type of the query results
    */
    *hash<string, AbstractDataField> getRecordType() {
        return DbDataProvider::getRecordTypeFromDescribeHash(record_desc ?? describeRecordColumns(stmt));
    }

    #! Returns the bulk data interface
    /** @return the bulk data interface

        @note
        - This object cannot be used after this call
        - Records that this object has already returned count for \c limit, \c max_records, and \c requires_result,
          so the interface returns only the records that are left
    */
    *AbstractDataProviderBulkRecordInterface getBulkApi(int block_size = DefaultBlockSize) {
        if (!stmt) {
            throw "INVALID-ITERATOR", "This object was already invalidated when a bulk iterator was created from it";
        }
        if (block_size <= 0) {
            throw "INVALID-BLOCK-SIZE", sprintf("block_size %d is invalid; the block size must be positive", block_size);
        }
        # drivers differ in whether a block read after a row begins with that row or after it, and the statement cannot
        # be read again after its end: the blocks are then made of the rows that this object still gives
        if (done || getRecordCount()) {
            return new DbRowBulkRecordInterface(block_size, self);
        }
        return new DbSelectBulkRecordInterface(block_size, remove release_transaction, remove stmt, requiresResult(),
            getMaxRecords(), getLimit(), sqlite_fields);
    }

    #! Increments the row pointer when retrieving rows from a select statement
    /**
        @return @ref True if there is a row to retrieve, @ref False if not (no more rows to be retrieved); once
        @ref False has been returned, every further call also returns @ref False without executing the query again

        @note Exceptions could be thrown by the DBI driver when the statement is executed; see the relevant DBI driver
        docs for more information
    */
    private bool nextImpl() {
        if (!stmt) {
            throw "INVALID-ITERATOR", "This object was invalidated when a bulk iterator was created from it";
        }
        if (done) {
            remove last_record;
            return False;
        }
        bool result = stmt.next();
        # Only the predicate sees NULL for an unrecognized SQLite value. The row returned by
        # getValue() keeps the stored value, including when a different branch of an OR matches.
        while (result && sqlite_condition) {
            hash<auto> row = getValue();
            foreach string field in (keys sqlite_fields) {
                if (exists row{field} && row{field}.typeCode() != sqlite_fields{field}) {
                    row{field} = NULL;
                }
            }
            if (matchGeneric(row, sqlite_condition, NOTHING)) {
                break;
            }
            result = stmt.next();
        }
        if (!result) {
            done = True;
            releaseTransaction();
        }
        return result;
    }

    #! Releases an implicit transaction with the last record, which is kept
    /** The caller can keep this object without another call to next(), and a transaction that is still open would then
        take in the caller's next changes and roll them back (qore#10446)
    */
    private lastRecordImpl() {
        if (!release_transaction) {
            return;
        }
        last_record = getValue();
        done = True;
        try {
            releaseTransaction();
        } catch (hash<ExceptionInfo> ex) {
            # MAX-RECORDS-EXCEEDED is the error to report
            if (max_records <= 0 || record_count <= max_records) {
                rethrow;
            }
        }
    }

    #! Releases the implicit transaction, if any
    private:internal releaseTransaction() {
        if (!release_transaction) {
            return;
        }
        # a description after the rollback would prepare the statement again, which starts a new transaction
        record_desc = getReleasedDescription();
        # not rolled back a second time, also not after an error: the next transaction would be the caller's
        release_transaction = False;
        stmt.rollback();
    }

    #! Returns the description of the columns to keep when the transaction is released
    /** reimplemented in subclasses that do not get their record type from the statement
    */
    private *hash<auto> getReleasedDescription() {
        return DbTableReadHelper::getDescription(stmt);
    }
}
}
