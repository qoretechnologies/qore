# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OpenSearchDataProvider module definition

/** OpenSearchBulkOperation.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the OpenSearchDataProvider module
public namespace OpenSearchDataProvider {
#! Bulk insert/upsert operation for OpenSearch
/** This class implements the AbstractDataProviderBulkOperation interface for OpenSearch bulk operations
*/
public class OpenSearchBulkOperation inherits SearchIndexDataProvider::SearchIndexBulkOperation {
    #! Creates the bulk operation object
    /** @param provider the data provider for the operation
        @param rest the REST client for OpenSearch
        @param index the index name for the bulk operations
        @param optype the operation type: "index", "create", "update", or "delete"
        @param block_size the block size for bulk operations (default: 1000)
        @param options additional options: pipeline, routing, refresh
    */
    constructor(DataProvider::AbstractDataProvider provider, RestClient::AbstractRestClient rest, string index,
            string optype, *int block_size, *hash<auto> options)
            : SearchIndexBulkOperation(provider, rest, index, optype, block_size, options, "OPENSEARCH-BULK-ERROR") {
    }
}
}
