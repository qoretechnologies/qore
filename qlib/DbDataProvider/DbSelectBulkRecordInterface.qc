# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbSelectBulkRecordInterface class definition

/* DbSelectBulkRecordInterface.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
public class DbSelectBulkRecordInterface inherits AbstractDataProviderBulkRecordInterface {
    private:internal {
        #! the statement being iterated
        AbstractSQLStatement stmt;

        # SQLite table fields to convert on read, also when the iterator hands off its statement
        *hash<string, int> sqlite_fields;

        # the transaction of the search
        DbSearchTransaction tx;

        #! the description of the columns, saved when the transaction was released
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
    /** @param block_size the number of records in a read block; must be a positive number
        @param ds the datasource to use
        @param where_cond must be empty; an exception will be thrown if search conditions are passed to this constructor
        @param select_options search options; assumed to have already been processed for validity before this call; contains:
        - \c sql (required): the SQL query
        - \c args (optional): a list of bind arguments to \a sql

        @throw DBSELECT-BULK-ERROR where_cond must be empty
    */
    constructor(int block_size, AbstractDatasource ds, *hash<auto> where_cond, hash<auto> select_options)
            : AbstractDataProviderBulkRecordInterface(block_size, select_options.requires_result,
                select_options.max_records, select_options.limit) {
        holder_id = get_object_unique_hash(self);
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        if (where_cond) {
            throw "DBSELECT-BULK-ERROR", sprintf("where_cond must be empty for %s; value provided: %y",
                self.className(), where_cond);
        }
        # release the transaction with a rollback in the destructor by default if we do not already have a transaction
        # lock
        bool release_transaction = !ds.currentThreadInTransaction();
        DbDataProviderBase::checkRawSqlAllowed("the \"sql\" search option", ds);
        stmt = ds.getSQLStatement();
        # the destructor does not run if the constructor fails, so an implicit transaction acquired by a failed
        # statement is released here
        try {
            # the values of the %d and %s markers and of the placeholders of the SQL, in their order
            call_object_method_args(stmt, "prepare", (select_options.sql,) + (select_options.args ?? ()));
        } catch (hash<ExceptionInfo> ex) {
            DbTableReadHelper::releaseImplicitTransaction(ds, !release_transaction);
            rethrow;
        }
        tx = new DbSearchTransaction(ds, stmt, release_transaction);
    }

    #! Creates the iterator
    /** @param block_size The number of records in a read block; must be a positive number
        @param release_transaction Should the transaction be released in the destructor
        @param stmt The SQL statement to iterate; must be already prepared
        @param requires_result if True, an empty result raises an exception
        @param max_records optional maximum number of records to return
        @param limit optional record limit
        @param sqlite_fields declared SQLite date and boolean fields from the table iterator
        @param ds the datasource of the statement; without it, the changes that data providers make in the transaction
        of the search are not committed with its end
    */
    constructor(int block_size, bool release_transaction, AbstractSQLStatement stmt, *bool requires_result,
            *int max_records, *int limit, *hash<string, int> sqlite_fields, *AbstractDatasource ds)
            : AbstractDataProviderBulkRecordInterface(block_size, requires_result, max_records, limit) {
        holder_id = get_object_unique_hash(self);
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        self.stmt = stmt;
        tx = new DbSearchTransaction(ds, stmt, release_transaction);
        self.sqlite_fields = sqlite_fields;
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

    #! Ensures that no rollback is performed when the object is destroyed
    /** Call this method before the last record is read: the search then keeps its transaction, which is otherwise
        released with the last record that it returns.  The transaction is then the caller's, who commits it or rolls
        it back, also with the changes that data providers made in it while the search was open
    */
    keepTransactionLock() {
        tx.giveUp();
    }

    #! Returns a native columnar block according to the block size
    /** @throw INVALID-ITERATOR the iterator is not pointing at a valid element

        @note This call moves the internal record pointer forward, therefore multiple calls of this methods will
        return different results as long as data is available
    */
    private *auto getShapedValueImpl() {
        return sqlite_fields ? getValueImpl() : readBlock(True);
    }

    #! Returns the native pipeline shape produced by getShapedValueImpl()
    private DataProviderShape getValueShapeImpl() {
        return sqlite_fields ? DataProviderShape::HashOfLists : DataProviderShape::BufferColumns;
    }

    #! Returns a hash of lists according to the block size
    /** @throw INVALID-ITERATOR the iterator is not pointing at a valid element

        @note This call moves the internal record pointer forward, therefore multiple calls of this methods will
        return different results as long as data is available
    */
    private *hash<string, list<auto>> getValueImpl() {
        hash<string, list<auto>> block = readBlock(False);
        return sqlite_fields ? DbTableReadHelper::sqliteColumns(block, sqlite_fields) : block;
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

    #! Reads a block; an error of the database ends the stream and its implicit transaction
    private:internal *auto readBlock(bool columnar) {
        tx.check();
        on_exit tx.claim();
        on_error {
            if (tx.failed()) {
                AbstractDataProviderBulkRecordInterface::markInvalid();
                tx.end();
            }
        }
        return columnar ? stmt.fetchColumnar(block_size) : stmt.fetchColumns(block_size);
    }

    #! Releases an implicit transaction as soon as iteration reaches the end
    private markInvalid() {
        AbstractDataProviderBulkRecordInterface::markInvalid();
        if (tx.releases()) {
            # a description after the rollback would prepare the statement again, which starts a new transaction
            record_desc = DbTableReadHelper::getDescription(stmt);
            tx.end();
        }
    }
}
}
