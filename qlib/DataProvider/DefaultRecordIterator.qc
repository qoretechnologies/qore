# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DefaultRecordIterator class definition

/* DefaultRecordIterator.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! Default record iterator class for data providers that do not support custom read / search APIs
/** @note This class supports the \c columns, \c limit, and \c offset search options
*/
public class DefaultRecordIterator<RecT> [legacy_raw] inherits AbstractDataProviderRecordIterator<RecT> {
    private {
        *AbstractIterator i;
        *hash<auto> where_cond;
        *hash<auto> search_options;
        *hash<string, AbstractDataField> record_type;
        int count = 0;
        *string subrecord;
        #! Optional template context for template reference resolution
        /** @since DataProvider 3.3
        */
        *hash<auto> template_context;
    }

    private:internal {
        #! The template context with the numbers of the texts in the condition, which are converted once
        *hash<auto> match_context;
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param i the iterator; must return a record hash in the getValue() method
        @param where_cond the search criteria
        @param search_options0 the search options after processing by validateSearchOptions()
        @param record_type the record type
        @param subrecord the optional name of a key of the record hash storing record data
        @param template_context optional context hash for template reference resolution
    */
    constructor(AbstractIterator i, *hash<auto> where_cond, *hash<auto> search_options0,
            *hash<string, AbstractDataField> record_type, *string subrecord,
            *hash<auto> template_context)
            : AbstractDataProviderRecordIterator(search_options0.requires_result,
                search_options0.max_records) {
        # a caller's literal may be narrowed (e.g. hash<string, string>), and converting the columns option to a
        # list would throw
        *hash<auto!> search_options = search_options0;
        self.i = i;
        if (where_cond && !(where_cond instanceof hash<DataProviderExpression>)) {
            AbstractDataProviderRecordIterator::checkGenericWhere(where_cond, record_type);
        }
        self.where_cond = where_cond instanceof hash<DataProviderExpression>
            ? AbstractDataProvider::prepareExpression(cast<hash<DataProviderExpression>>(where_cond))
            : where_cond;
        self.template_context = template_context;
        match_context = dp_add_text_numbers(template_context, self.where_cond);
        if (exists search_options.columns && search_options.columns.typeCode() != NT_LIST) {
            search_options.columns = list(search_options.columns);
        }
        self.search_options = search_options;
        self.record_type = record_type;
        self.subrecord = subrecord;
    }

    #! returns @ref True "True" if the iterator is currently pointing at a valid element, @ref False "False" if not
    /** @return @ref True "True" if the iterator is currently pointing at a valid element, @ref False "False" if not
    */
    bool valid() {
        return i && i.valid();
    }

    #! returns a single record if the iterator is valid
    /** The wrapped iterator determines the error code.

        @throw INVALID-ITERATOR there is no current record (for example, a generator iterator)
        @throw ITERATOR-ERROR there is no current record in a list-backed iterator
    */
    RecT getValue() {
        if (exists subrecord && search_options.columns) {
            hash<auto> rv = i.getValue();
            rv{subrecord} = rv{subrecord}{search_options.columns};
            RecT typed_rv = rv;
            return typed_rv;
        }
        RecT rv = search_options.columns ? i.getValue(){search_options.columns} : i.getValue();
        return rv;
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
        return record_type;
    }

    #! Moves the current position to the next element; returns @ref False if there are no more elements
    /** This method will return @ref True again after it returns @ref False once if the object being iterated is not
        empty, otherwise it will always return @ref False.  The iterator object should not be used after this method
        returns @ref False

        @return @ref False if there are no more elements (in which case the iterator object is invalid and should not
        be used); @ref True if successful (meaning that the iterator object is valid)
    */
    private bool nextImpl() {
        if (!i) {
            return False;
        }
        # stop before pulling anything when the limit has already been reached.  The same test is made again
        # below, on the next matching record, but reaching it means reading everything between this call and
        # that record first - and where the wrapped iterator fetches from a service a record at a time, that
        # is a search for one matching record reading the whole collection to find a second one it was never
        # going to return.
        if (atLimit()) {
            delete i;
            return False;
        }
        while (i.next()) {
            if (!where_cond || (where_cond instanceof hash<DataProviderExpression>
                    ? matchGeneric(i.getValue(), cast<hash<DataProviderExpression>>(where_cond), match_context)
                    : matchGeneric(i.getValue(), where_cond, match_context, record_type))) {
                # the limit is tested before the offset, so that a limit already reached stops the walk
                # rather than skipping records to an offset that can produce nothing
                if (atLimit()) {
                    delete i;
                    return False;
                }
                if (count < search_options.offset) {
                    ++count;
                    continue;
                }
                ++count;
                return True;
            }
        }
        # Release the wrapped iterator as soon as it is exhausted. Database iterators can own implicit transactions,
        # and callers commonly keep the outer iterator object alive after next() returns False.
        delete i;
        return False;
    }

    #! Returns True if as many records have been returned as the search options allow
    /** A limit of zero is reached before anything is read, whatever the offset.  Answering that with the
        offset arithmetic would compare a negative count against zero and read the whole offset first, which
        for a service-backed iterator is a search that fetches records it was never going to return.
    */
    private bool atLimit() {
        if (!exists search_options.limit || search_options.limit < 0) {
            return False;
        }
        if (!search_options.limit) {
            return True;
        }
        return search_options.offset > 0
            ? (count - search_options.offset) == search_options.limit
            : count == search_options.limit;
    }
}
}
