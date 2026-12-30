# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreSalePaymentsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Cin7Core sale payments collection data provider
public class Cin7CoreSalePaymentsDataProvider inherits Cin7CoreSalePartsDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "sale-payments",
            "desc": "Cin7Core sale payments data provider - list and search payments",
            "type": "Cin7CoreSalePaymentsDataProvider",
            "supports_read": True,
            "supports_native_search": True,
            "has_record": True,
            "search_options": SearchOptions,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = BaseConstructorOptions;

        #! Search options
        const SearchOptions = {
            "SaleID": SaleIdOption,
            "ModifiedSince": ModifiedSinceOption,
            "Page": PageOption,
            "Limit": LimitOption,
        };
    }

    private {
        #! Record type
        static Cin7CoreSalePaymentDataType recordType();
    }

    #! Creates the object with a REST client
    constructor(Cin7CoreRestClient::Cin7CoreRestClientIo rest) : Cin7CoreSalePartsDataProviderBase(rest) {
    }

    #! Creates the object with a connection
    constructor(Cin7CoreRestClient::Cin7CoreRestConnection conn) : Cin7CoreSalePartsDataProviderBase(conn) {
    }

    #! Creates the object with options
    constructor(*hash<auto> options) : Cin7CoreSalePartsDataProviderBase(options) {
    }

    #! Returns the provider name
    string getName() {
        return "sale-payments";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Cin7Core sale payments data provider - list and search payments";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Returns @ref True if a sale of the list has payments
    private bool hasParts(hash<auto> sale) {
        return sale.PaidAmount || sale.CombinedPaymentTotal
            || !inlist(sale.CombinedPaymentStatus, (NOTHING, "UNPAID", "VOIDED"));
    }

    #! Returns the sale with the given ID; a payment has all values itself, so the list of sales is not needed
    private hash<auto> getSaleById(string sale_id) {
        return {"SaleID": sale_id};
    }

    #! Reads the payments of a sale
    private list<hash<auto>> getParts(hash<auto> sale) {
        return doGet("/sale/payment", {"SaleID": sale.SaleID}) ?? ();
    }

    #! Returns the payments that the search asks for
    private *list<hash<auto>> filterParts(list<hash<auto>> parts, *hash<auto> search_options) {
        return parts;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

} # namespace Cin7CoreDataProvider
