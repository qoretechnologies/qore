# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbSelectBulkRecordInterface class definition

/** DbSelectBulkRecordInterface.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

        #! release the transaction with a rollback in the destructor?
        bool release_transaction;

        #! the description of the columns, saved when the transaction was released
        *hash<auto> record_desc;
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
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        if (where_cond) {
            throw "DBSELECT-BULK-ERROR", sprintf("where_cond must be empty for %s; value provided: %y",
                self.className(), where_cond);
        }
        # release the transaction with a rollback in the destructor by default if we do not already have a transaction
        # lock
        release_transaction = !ds.currentThreadInTransaction();
        DbDataProviderBase::checkRawSqlAllowed("the \"sql\" search option", ds);
        stmt = ds.getSQLStatement();
        # the destructor does not run if the constructor fails, so an implicit transaction acquired by a failed
        # statement is released here
        try {
            stmt.prepare(select_options.sql);
            if (select_options.args) {
                stmt.bindArgs(select_options.args);
            }
        } catch (hash<ExceptionInfo> ex) {
            DbTableReadHelper::releaseImplicitTransaction(ds, !release_transaction);
            rethrow;
        }
    }

    #! Creates the iterator
    /** @param block_size The number of records in a read block; must be a positive number
        @param release_transaction Should the transaction be released in the destructor
        @param stmt The SQL statement to iterate; must be already prepared
        @param requires_result if True, an empty result raises an exception
        @param max_records optional maximum number of records to return
        @param limit optional record limit
        @param sqlite_fields declared SQLite date and boolean fields from the table iterator
    */
    constructor(int block_size, bool release_transaction, AbstractSQLStatement stmt, *bool requires_result,
            *int max_records, *int limit, *hash<string, int> sqlite_fields)
            : AbstractDataProviderBulkRecordInterface(block_size, requires_result, max_records, limit) {
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        self.release_transaction = release_transaction;
        self.stmt = stmt;
        self.sqlite_fields = sqlite_fields;
    }

    #! rolls back the transaction if a transaction lock was acquired in the constructor and keepTransactionLock() was not called
    destructor() {
        if (release_transaction) {
            stmt.rollback();
        }
    }

    #! Ensures that no rollback is performed when the object is destroyed
    /** Call this method before the last record is read: the search then keeps its transaction, which is otherwise
        released with the last record that it returns
    */
    keepTransactionLock() {
        release_transaction = False;
    }

    #! Returns a native columnar block according to the block size
    /** @throw INVALID-ITERATOR the iterator is not pointing at a valid element

        @note This call moves the internal record pointer forward, therefore multiple calls of this methods will
        return different results as long as data is available
    */
    private *auto getShapedValueImpl() {
        return sqlite_fields ? getValueImpl() : stmt.fetchColumnar(block_size);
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
        hash<string, list<auto>> block = stmt.fetchColumns(block_size);
        return sqlite_fields ? DbTableReadHelper::sqliteColumns(block, sqlite_fields) : block;
    }

    #! Returns the record description, if available
    /** @return the record type of the query results
    */
    *hash<string, AbstractDataField> getRecordType() {
        return DbDataProvider::getRecordTypeFromDescribeHash(record_desc ?? describeRecordColumns(stmt));
    }

    #! Releases an implicit transaction as soon as iteration reaches the end
    private markInvalid() {
        AbstractDataProviderBulkRecordInterface::markInvalid();
        if (release_transaction) {
            # a description after the rollback would prepare the statement again, which starts a new transaction
            record_desc = DbTableReadHelper::getDescription(stmt);
            # not rolled back a second time, also not after an error: the next transaction would be the caller's
            release_transaction = False;
            stmt.rollback();
        }
    }
}
}
