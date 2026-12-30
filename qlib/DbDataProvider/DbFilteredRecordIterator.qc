# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbFilteredRecordIterator class definition

/** DbFilteredRecordIterator.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Applies the part of a condition that the database cannot evaluate, the paging and the projection to the rows read
/** Like @ref DataProvider::DefaultRecordIterator "DefaultRecordIterator", but the iterator of the rows, which can own
    an implicit transaction, is released with the last record, not only with the call after it (qore#10446)
*/
class DbFilteredRecordIterator inherits DefaultRecordIterator<hash<auto>> {
    private:internal {
        #! The last record, if the iterator of the rows was released when it was read
        *hash<auto> last_record;
    }

    #! Creates the iterator; see DefaultRecordIterator::constructor()
    constructor(AbstractDbRecordIterator i, *hash<auto> where_cond, *hash<auto> search_options,
            *hash<string, AbstractDataField> record_type)
            : DefaultRecordIterator(i, where_cond, search_options, record_type) {
    }

    #! Returns @ref True if the iterator is currently pointing at a valid element
    bool valid() {
        return exists last_record || DefaultRecordIterator::valid();
    }

    #! Returns a single record if the iterator is valid
    hash<auto> getValue() {
        return last_record ?? DefaultRecordIterator::getValue();
    }

    #! Moves to the next record that matches
    private bool nextImpl() {
        remove last_record;
        bool rv = DefaultRecordIterator::nextImpl();
        # the record just read is not yet counted in "record_count"
        if (rv && (atLimit() || (max_records > 0 && record_count >= max_records))) {
            last_record = getValue();
            delete i;
        }
        return rv;
    }
}
}
