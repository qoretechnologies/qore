# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DefaultBulkUpserter class definition

/** DefaultBulkUpserter.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! Default builk inserter class
public class DefaultBulkUpserter inherits AbstractDataProviderBulkOperation {
    #! Creates the object
    constructor(AbstractDataProvider provider, *int block_size)
            : AbstractDataProviderBulkOperation(provider, "upsert", block_size) {
    }

    #! flushes queued data to the database
    private flushImpl() {
        provider.upsertRecordsBulk(buf);
    }

    #! Upserts records with no fields that were buffered when the buffer had no columns
    /** Upserts them with
        @ref AbstractDataProvider::upsertRecordsBulk(list<auto>, *hash<auto>) "AbstractDataProvider::upsertRecordsBulk()"
        given a list of empty hashes, which upserts each of them as
        @ref AbstractDataProvider::upsertRecord() "AbstractDataProvider::upsertRecord()" does

        @param count the number of records with no fields to upsert

        @since DataProvider 3.13
    */
    private flushEmptyRecordsImpl(int count) {
        provider.upsertRecordsBulk(AbstractDataProcessor::repeatValue({}, count));
    }

    #! Flushes the buffer when the field set changes so omitted fields are not written as NOTHING
    private bool groupByFieldSet() {
        return True;
    }
}
}
