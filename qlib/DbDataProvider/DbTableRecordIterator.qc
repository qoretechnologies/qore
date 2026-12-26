# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbTableRecordIterator class definition

/** DbTableRecordIterator.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
public class DbTableRecordIterator inherits AbstractDbRecordIterator {
    private:internal {
        # the table being iterated; private:internal, as a subclass that put a table that it was lent in place of a
        # table of a class of its own would have the library act on the lent table's connection (qore#8977)
        AbstractTable table;
    }

    private {
        #! the \c "recursive" search option, if any: the rows are those of a recursive query
        *hash<auto> recursive;
    }

    #! creates the iterator
    /** @param table the table to iteratate
        @param where_cond the where clause hash for the select
        @param search_options search options; assumed to have already been processed for validity before this call
        @param residual a predicate evaluated on the returned rows, if any
    */
    constructor(AbstractTable table, *hash<auto> where_cond, *hash<auto> search_options,
            *hash<DataProviderExpression> residual = NOTHING)
        : AbstractDbRecordIterator(!table.getDatasource().currentThreadInTransaction() && !search_options.forupdate,
            # the object does not exist yet if the statement fails, so an implicit transaction acquired by it is
            # released there
            DbTableReadHelper::getTableStatement(table, search_options - ("requires_result", "max_records")
                + {"where": where_cond}),
            search_options) {
        self.table = table;
        recursive = search_options.recursive;
        on_error DbTableReadHelper::releaseImplicitTransaction(table.getDatasource(), !release_transaction);
        sqlite_fields = DbTableReadHelper::sqliteFields(table, search_options);
        if (sqlite_fields && residual) {
            AbstractDataProvider::translateFieldReferences(residual,
                hash<DataProviderFieldReference> sub (hash<DataProviderFieldReference> ref) {
                    if (exists sqlite_fields{ref.field}) {
                        sqlite_predicate_fields{ref.field} = sqlite_fields{ref.field};
                    }
                    return ref;
                });
        }
    }

    #! Returns the value of the given field in the current record, if the iterator is valid
    /** @param key the name of the field

        @return the value of the given field in the current record, if the iterator is valid

        @throw FIELD-ERROR invalid or unknown field name
    */
    auto memberGate(string key) {
        return doMemberGate(key);
    }

    #! Returns the record description, if available
    /** @return the record type of the iterator
    */
    *hash<string, AbstractDataField> getRecordType() {
        return DbTableReadHelper::getSearchRecordType(table, {"recursive": recursive});
    }
}
}
