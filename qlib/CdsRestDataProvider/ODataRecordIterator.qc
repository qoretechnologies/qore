# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ODataRecordIterator class definition

/** ODataRecordIterator.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the CdsRestDataProvider module
public namespace CdsRestDataProvider {
#! Defines the unified record iterator class for OData entity iterators
/** Supports both Dynamics 365 CDS and Business Central with optional company scoping and pagination
*/
public class ODataRecordIterator inherits AbstractODataRecordIterator {
    private:internal {
        #! The greatest number of pages in a row that can have no record
        const MaxEmptyPages = 1000;

        #! The next links that were followed
        hash<string, bool> followed_links = {};

        #! The number of pages read
        int page_count = 1;

        #! The number of pages in a row that had no record
        int empty_pages = 0;
    }

    #! creates the iterator
    /** @param rest the REST client connection
        @param entity_name the name of the entity (for CDS) or entity path (includes company for BC)
        @param record_info record information describing the entity
        @param where_cond the where clause for the query, if any
        @param search_options search options; assumed to have already been processed for validity before this call;
        with a \c limit of 0, there are no records and no request is made
    */
    constructor(CdsRestClient::CdsRestClientIo rest, string entity_name, hash<ODataRecordInfo> record_info,
            *hash<auto> where_cond, *hash<auto> search_options)
            : AbstractODataRecordIterator(rest, record_info, search_options) {
        # Make query; the value of each option is percent-encoded on its own, so that no character of a string
        # literal ends the option
        hash<string, string> opts = makeQueryOptions(where_cond, search_options);
        *string query = AbstractODataRecordIterator::joinQueryOptions(opts);
        if (exists search_options.limit && search_options.limit == 0) {
            i = new ListHashIterator(());
            return;
        }
        try {
            string uri = CdsRestDataProviderBase::encodeRequestPath(entity_name);
            if (opts) {
                uri += "?" + AbstractODataRecordIterator::encodeQueryOptions(opts);
            }
            hash<RestClient::RestResponseInfo> resp = rest.restGet(uri);
            i = new ListHashIterator(resp.body.value ?? ());
            # Save next link for pagination
            nextLink = resp.body."@odata.nextLink";
        } catch (hash<ExceptionInfo> ex) {
            # the query is added to the exception argument, which includes the response of an error response
            hash<auto> ex_arg = ex.arg.typeCode() == NT_HASH ? ex.arg : {};
            throw ex.err, ex.desc, ex_arg + {"query": query};
        }
    }

    #! Increments the row pointer when retrieving rows from a select statement
    /** Implements pagination support via \c \@odata.nextLink.  A page with no record that has a next link is not the
        end of the result, so the next link is followed; a page that repeats a next link, and more than 1,000 pages
        with no record in a row, are errors, so that a service cannot make the search endless

        @return @ref True if there is a row to retrieve, @ref False if not

        @throw PAGINATION-CYCLE-ERROR the service repeated a next link
        @throw PAGINATION-LIMIT-ERROR the service sent more than 1,000 pages with no record in a row
    */
    private bool nextImpl() {
        while (!i.next()) {
            if (!nextLink) {
                return False;
            }
            try {
                if (empty_pages > MaxEmptyPages) {
                    throw "PAGINATION-LIMIT-ERROR", sprintf("the service sent more than %d pages with no record in a "
                        "row", MaxEmptyPages);
                }
                ++page_count;
                # raises an error if the link was followed before; the number of pages with records is not limited
                AbstractDataProvider::checkPaginationProgress(\followed_links, nextLink, page_count, page_count);
                # the next link is an absolute URL; requests take its path
                hash<RestClient::RestResponseInfo> resp = rest.restDoRequestTarget("GET",
                    <RestClient::RestRequestTarget>{"mode": RestClient::RestPathMode::OriginAbsolute,
                        "path": CdsRestDataProviderBase::getRequestPath(nextLink)}, NOTHING, NOTHING);
                i = new ListHashIterator(resp.body.value ?? ());
                empty_pages = resp.body.value ? 0 : empty_pages + 1;
                nextLink = resp.body."@odata.nextLink";
            } catch (hash<ExceptionInfo> ex) {
                # Clear pagination state and rethrow - caller should be aware of the error
                nextLink = NOTHING;
                rethrow;
            }
        }
        return True;
    }
}
}
