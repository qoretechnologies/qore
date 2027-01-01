# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDbRecordIterator class definition

/* AbstractDbRecordIterator.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

        # the transaction of the search
        DbSearchTransaction tx;
    }

    private {
        # SQLite table fields to convert on read, also when the iterator hands off its statement
        *hash<string, int> sqlite_fields;
        *hash<DataProviderExpression> sqlite_condition;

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

    private:internal {
        #! The identity of the object that the constructor created
        /** A copy has the members of the original, also this one, but another identity, so the destructor of a copy,
            also of one that failed, does nothing
        */
        *string holder_id;
    }

    #! creates the iterator
    /** @param release_transaction release the transaction with a rollback in the destructor?
        @param stmt the SQL statement to iterate
        @param search_options search options
        @param ds the datasource of the statement; without it, the changes that data providers make in the transaction
        of the search are not committed with its end
    */
    constructor(bool release_transaction, AbstractSQLStatement stmt, *hash<auto> search_options,
            *AbstractDatasource ds)
            : AbstractDataProviderRecordIterator(search_options.requires_result,
                search_options.max_records, search_options.limit) {
        holder_id = get_object_unique_hash(self);
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        self.stmt = stmt;
        tx = new DbSearchTransaction(ds, stmt, release_transaction);
    }

    #! Objects of this class cannot be copied
    /** A copy would share the statement and the transaction of the search with the original

        @throw COPY-ERROR always
    */
    copy() {
        throw "COPY-ERROR", sprintf("a %s cannot be copied", self.className());
    }

    #! Ends the transaction automatically if applicable
    /** Ends the transaction if this search began it, it is still open, and keepTransactionLock() was not called; see
        @ref dbdataprovider_search_transactions

        @throw SEARCH-CHANGES-LOST changes that data providers made in the transaction were not stored
    */
    destructor() {
        if (get_object_unique_hash(self) != holder_id) {
            return;
        }
        tx.end();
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
    /** @throw INVALID-ITERATOR the search has ended or a bulk iterator has taken over the statement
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
        # after a commit or a rollback, the statement would be executed again
        if (!stmt.active()) {
            tx.check();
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
        released with the last record that it returns.  The transaction is then the caller's, who commits it or rolls
        it back, also with the changes that data providers made in it while the search was open
    */
    keepTransactionLock() {
        tx.giveUp();
    }

    #! Returns the record description, if available
    /** @return the record type of the query results
    */
    *hash<string, AbstractDataField> getRecordType() {
        if (!record_desc) {
            tx.check();
            on_exit tx.claim();
            return DbDataProvider::getRecordTypeFromDescribeHash(describeRecordColumns(stmt));
        }
        return DbDataProvider::getRecordTypeFromDescribeHash(record_desc);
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
        bool release_transaction = tx.releases();
        tx.giveUp(True);
        return new DbSelectBulkRecordInterface(block_size, release_transaction, remove stmt, requiresResult(),
            getMaxRecords(), getLimit(), sqlite_fields, tx.getDatasource());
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
        bool result;
        if (stmt.active()) {
            # the usual row: the statement was executed, and its transaction is open; no further call, as each one adds
            # a tenth to the cost of a row
            try {
                result = stmt.next();
            } catch (hash<ExceptionInfo> ex) {
                # an error of the end follows the error of the database in the exception
                on_exit endFailedRead();
                rethrow;
            }
        } else {
            result = nextRow();
        }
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
            result = nextRow();
        }
        if (!result) {
            done = True;
            releaseTransaction();
        }
        return result;
    }

    #! Reads the first or the next row; an error of the database ends the search and its implicit transaction
    private:internal bool nextRow() {
        tx.check();
        on_exit tx.claim();
        on_error endFailedRead();
        return stmt.next();
    }

    #! Ends the search and its implicit transaction after an error of the database
    private:internal endFailedRead() {
        if (tx.failed()) {
            done = True;
            tx.end();
        }
    }

    #! Releases an implicit transaction with the last record, which is kept
    /** The caller can keep this object without another call to next(), and a transaction that is still open would then
        take in the caller's next changes and roll them back (qore#10446)
    */
    private lastRecordImpl() {
        if (!tx.releases()) {
            return;
        }
        last_record = getValue();
        done = True;
        releaseTransaction();
    }

    #! Returns @ref True if the end of the search ends its transaction
    private bool releasesTransaction() {
        return tx.releases();
    }

    #! Releases the implicit transaction, if any
    private:internal releaseTransaction() {
        if (!tx.releases()) {
            return;
        }
        # a description after the rollback would prepare the statement again, which starts a new transaction
        record_desc = getReleasedDescription();
        tx.end();
    }

    #! Returns the description of the columns to keep when the transaction is released
    /** reimplemented in subclasses that do not get their record type from the statement
    */
    private *hash<auto> getReleasedDescription() {
        return DbTableReadHelper::getDescription(stmt);
    }
}
}
