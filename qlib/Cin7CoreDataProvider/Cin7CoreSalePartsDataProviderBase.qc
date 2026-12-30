# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreSalePartsDataProviderBase.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the Cin7CoreDataProvider module
public namespace Cin7CoreDataProvider {

#! Base class for the searches for parts of sales: invoices, credit notes, payments or fulfilments
/** The service only gives the parts of one sale at a time.  Without the ID of a sale, a page of the list of sales is
    read first, and then the parts of each of its sales that has any, with one request for each.

    @since Cin7CoreDataProvider 1.5
*/
public class Cin7CoreSalePartsDataProviderBase inherits Cin7CoreDataProviderBase {
    public {
        #! The most sales in a page if no sale is given; the service allows 60 requests in a minute
        const MaxSales = 30;

        #! Search option for the ID of the sale
        const SaleIdOption = <DataProviderOptionInfo>{
            "display_name": "Sale ID",
            "short_desc": "Filter by sale ID",
            "type": AbstractDataProviderType::get(StringOrNothingType),
            "desc": "Only search in this sale. Without it, a page of sales is searched, with one request to Cin7 Core "
                "for each sale that has such records",
            "preselected": True,
        };

        #! Search option for the time of the change
        const ModifiedSinceOption = <DataProviderOptionInfo>{
            "display_name": "Modified since",
            "short_desc": "Filter by modification date of the sale",
            "type": AbstractDataProviderType::get(DateOrNothingType),
            "desc": "Only search in sales that were modified after this date/time; not possible together with a sale "
                "ID",
        };

        #! Search option for the page
        const PageOption = <DataProviderOptionInfo>{
            "display_name": "Page",
            "short_desc": "Page number",
            "type": AbstractDataProviderType::get(IntOrNothingType),
            "desc": "Page number for pagination (starting at 1). Without a sale ID, the pages are pages of sales: page "
                "2 starts with the first sale after those of page 1",
        };

        #! Search option for the size of the page
        const LimitOption = <DataProviderOptionInfo>{
            "display_name": "Limit",
            "short_desc": "Results per page",
            "type": AbstractDataProviderType::get(IntOrNothingType),
            "desc": "With a sale ID: the number of results per page (default 100). Without one: the number of sales "
                "that are searched (default and maximum 30, as Cin7 Core allows 60 requests per minute); the number of "
                "results can be higher or lower",
        };
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest) : Cin7CoreDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn) : Cin7CoreDataProviderBase(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : Cin7CoreDataProviderBase(options) {
    }

    #! Returns @ref True if a sale of the list has such parts
    /** @param sale the sale as the service gives it in \c /saleList
    */
    abstract private bool hasParts(hash<auto> sale);

    #! Reads the parts of a sale; makes one request
    /** @param sale the sale as the service gives it in \c /saleList; it can have only its ID
    */
    abstract private list<hash<auto>> getParts(hash<auto> sale);

    #! Returns the parts that the search asks for
    abstract private *list<hash<auto>> filterParts(list<hash<auto>> parts, *hash<auto> search_options);

    #! Returns the number of a part to look for in the list of sales, if the search has one
    private *string getSearchNumber(*hash<auto> search_options) {
    }

    #! Returns the sale with the given ID as the service gives it in \c /saleList
    private hash<auto> getSaleById(string sale_id) {
        return getListedSales({"SaleID": sale_id})[0] ?? {"SaleID": sale_id};
    }

    #! Searches for parts of sales
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        list<hash<auto>> records;
        if (search_options.SaleID.val()) {
            checkFilters(search_options, "ModifiedSince", "together with a sale ID");
            records = getPage(filterParts(getParts(getSaleById(search_options.SaleID)), search_options),
                search_options);
        } else {
            int limit = search_options.Limit.val() ? search_options.Limit : MaxSales;
            if (limit > MaxSales) {
                throw "CIN7CORE-LIMIT-ERROR", sprintf("the limit %d is too high without a sale ID: one request is "
                    "made for each sale, and Cin7 Core allows 60 requests per minute; enter %d or less", limit,
                    MaxSales);
            }
            list<hash<auto>> sales = getListedSales(search_options{"ModifiedSince", "Page"} + {"Limit": limit},
                getSearchNumber(search_options));
            records = filterParts((foldl $1 + $2, (map getParts($1), sales, hasParts($1))) ?? (), search_options)
                ?? ();
        }

        return new DefaultRecordIterator<hash<auto>>(new ListHashIterator(records), where_cond, search_options,
            getRecordTypeImpl(search_options));
    }
}

} # namespace Cin7CoreDataProvider
