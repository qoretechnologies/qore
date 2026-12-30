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

        # the transaction of the search
        DbSearchTransaction tx;

        #! use the native buffer-column shape
        bool use_columnar = True;

        #! the \c "recursive" search option, if any: the rows are those of a recursive query
        *hash<auto> recursive;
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
        @param table the table to iteratate
        @param where_cond the search criteria; will be processed by processFieldValues()
        @param search_options search options; assumed to have already been processed for validity before this call
    */
    constructor(int block_size, AbstractTable table, *hash<auto> where_cond, *hash<auto> search_options)
            : AbstractDataProviderBulkRecordInterface(block_size, search_options.requires_result,
                search_options.max_records, search_options.limit) {
        holder_id = get_object_unique_hash(self);
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        self.table = table;
        recursive = search_options.recursive;
        # release the transaction with a rollback in the destructor if we do not already have a transaction lock
        bool release_transaction = !table.getDatasource().currentThreadInTransaction() && !search_options.forupdate;
        # the destructor does not run if the constructor fails, so an implicit transaction acquired by the
        # statement is released there
        stmt = DbTableReadHelper::getTableStatement(table, search_options - ("requires_result", "max_records")
            + {"where": where_cond});

        on_error DbTableReadHelper::releaseImplicitTransaction(table.getDatasource(), !release_transaction);
        tx = new DbSearchTransaction(table.getDatasource(), stmt, release_transaction);
        sqlite_fields = DbTableReadHelper::sqliteFields(table, search_options);
        use_columnar = !sqlite_fields;
        foreach AbstractColumn col in (table.describe().iterator()) {
            if (col.qore_type == Type::Binary) {
                use_columnar = False;
                break;
            }
        }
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

    #! Returns True if the transaction is implicit and will be automatically ended
    /** The transaction is ended automatically when all rows have been iterated or when the object is destroyed,
        whichever comes first; the block that reaches the \c limit search option is the end of the rows

        @return True if the transaction is implicit and will be automatically ended (see
        @ref dbdataprovider_search_transactions)
    */
    bool implicitTransaction() {
        return tx.releases();
    }

    #! Returns a native columnar block according to the block size
    /** @throw INVALID-ITERATOR the iterator is not pointing at a valid element

        @note
        - This call moves the internal record pointer forward, therefore multiple calls of this methods will
          return different results as long as data is available
        - If an implicit transaction is being used, reaching the end of the data will automatically end the
          transaction (see @ref dbdataprovider_search_transactions)
    */
    private *auto getShapedValueImpl() {
        return use_columnar ? readBlock(True) : getValueImpl();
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
        - If an implicit transaction is being used, reaching the end of the data will automatically end the
          transaction (see @ref dbdataprovider_search_transactions)
    */
    private *hash<string, list<auto>> getValueImpl() {
        hash<string, list<auto>> block = readBlock(False);
        return sqlite_fields ? DbTableReadHelper::sqliteColumns(block, sqlite_fields) : block;
    }

    #! Returns the record description, if available
    /** @return the record type of the table
    */
    *hash<string, AbstractDataField> getRecordType() {
        return DbTableReadHelper::getSearchRecordType(table, {"recursive": recursive});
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

    #! Called when the iterator is marked as invalid
    private markInvalid() {
        AbstractDataProviderBulkRecordInterface::markInvalid();
        # no more data
        tx.end();
    }
}
}
