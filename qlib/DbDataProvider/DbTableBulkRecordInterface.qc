# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbTableBulkRecordInterface class definition

/** DbTableBulkRecordInterface.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
public class DbTableBulkRecordInterface inherits AbstractDataProviderBulkRecordInterface {
    private:internal {
        #! The table being iterated
        AbstractTable table;

        #! the statement being iterated
        AbstractSQLStatement stmt;

        # SQLite table fields to convert on read, also when the iterator hands off its statement
        *hash<string, int> sqlite_fields;

        #! release the transaction with a rollback in the destructor?
        bool release_transaction;

        #! use the native buffer-column shape
        bool use_columnar = True;

        #! the \c "recursive" search option, if any: the rows are those of a recursive query
        *hash<auto> recursive;
    }

    #! creates the iterator
    /** @param block_size the number of records in a read block; must be a positive number
        @param table the table to iteratate
        @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options search options; assumed to have already been processed for validity before this call
    */
    constructor(int block_size, AbstractTable table, *hash<auto> where_cond, *hash<auto> search_options)
            : AbstractDataProviderBulkRecordInterface(block_size, search_options.requires_result,
                search_options.max_records, search_options.limit) {
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        self.table = table;
        recursive = search_options.recursive;
        # release the transaction with a rollback in the destructor if we do not already have a transaction lock
        release_transaction = !table.getDatasource().currentThreadInTransaction() && !search_options.forupdate;
        # the destructor does not run if the constructor fails, so an implicit transaction acquired by the
        # statement is released there
        stmt = DbTableReadHelper::getTableStatement(table, search_options - ("requires_result", "max_records")
            + {"where": where_cond});

        on_error DbTableReadHelper::releaseImplicitTransaction(table.getDatasource(), !release_transaction);
        sqlite_fields = DbTableReadHelper::sqliteFields(table, search_options);
        use_columnar = !sqlite_fields;
        foreach AbstractColumn col in (table.describe().iterator()) {
            if (col.qore_type == Type::Binary) {
                use_columnar = False;
                break;
            }
        }
    }

    #! Rolls back the transaction if applicable
    /** Rolls back the transaction if a transaction lock was acquired in the constructor, keepTransactionLock()
        was not called, and the transaction was not already rolled back by reaching the end of the data
    */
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

    #! Returns True if the transaction is implicit and will be automatically rolled back
    /** The transaction is rolled back automatically when all rows have been iterated or when the object is destroyed,
        whichever comes first; the block that reaches the \c limit search option is the end of the rows

        @return True if the transaction is implicit and will be automatically rolled back
    */
    bool implicitTransaction() {
        return release_transaction;
    }

    #! Returns a native columnar block according to the block size
    /** @throw INVALID-ITERATOR the iterator is not pointing at a valid element

        @note
        - This call moves the internal record pointer forward, therefore multiple calls of this methods will
          return different results as long as data is available
        - If an implicit transaction is being used, reaching the end of the data will automatically roll back the
          transaction
    */
    private *auto getShapedValueImpl() {
        return use_columnar ? stmt.fetchColumnar(block_size) : getValueImpl();
    }

    #! Returns the native pipeline shape produced by getShapedValueImpl()
    private DataProviderShape getValueShapeImpl() {
        return use_columnar ? DataProviderShape::BufferColumns : DataProviderShape::HashOfLists;
    }

    #! Returns a hash of lists according to the block size
    /** @throw INVALID-ITERATOR the iterator is not pointing at a valid element

        @note
        - This call moves the internal record pointer forward, therefore multiple calls of this methods will
          return different results as long as data is available
        - If an implicit transaction is being used, reaching the end of the data will automatically roll back the
          transaction
    */
    private *hash<string, list<auto>> getValueImpl() {
        hash<string, list<auto>> block = stmt.fetchColumns(block_size);
        return sqlite_fields ? DbTableReadHelper::sqliteColumns(block, sqlite_fields) : block;
    }

    #! Returns the record description, if available
    /** @return the record type of the table
    */
    *hash<string, AbstractDataField> getRecordType() {
        return DbTableReadHelper::getSearchRecordType(table, {"recursive": recursive});
    }

    #! Called when the iterator is marked as invalid
    private markInvalid() {
        AbstractDataProviderBulkRecordInterface::markInvalid();
        if (release_transaction) {
            # no more data; roll back the implicit transaction, and not a second time, also not after an error: the
            # next transaction would be the caller's
            release_transaction = False;
            stmt.rollback();
        }
    }
}
}
