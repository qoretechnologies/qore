# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreFindSaleInvoiceDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Cin7Core sale invoices collection data provider
public class Cin7CoreFindSaleInvoiceDataProvider inherits Cin7CoreSalePartsDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "find-sale-invoice",
            "desc": "Cin7Core sale invoice data provider - find invoices for sales",
            "type": "Cin7CoreFindSaleInvoiceDataProvider",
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
            "InvoiceNumber": <DataProviderOptionInfo>{
                "display_name": "Invoice number",
                "short_desc": "Filter by invoice number",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Return a specific invoice by number",
                "preselected": True,
            },
            "Status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by status",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter invoices by status",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "Draft", "desc": "Draft invoice"},
                    <AllowedValueInfo>{"value": "Authorized", "desc": "Authorized invoice"},
                    <AllowedValueInfo>{"value": "Void", "desc": "Voided invoice"},
                ),
            },
            "ModifiedSince": ModifiedSinceOption,
            "Page": PageOption,
            "Limit": LimitOption,
        };
    }

    private {
        #! Record type
        static Cin7CoreInvoiceDataType recordType();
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
        return "find-sale-invoice";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Cin7Core sale invoice data provider - find invoices for sales";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Returns @ref True if a sale of the list has invoices
    private bool hasParts(hash<auto> sale) {
        return inlist(sale.CombinedInvoiceStatus, ("DRAFT", "AUTHORISED", "PAID", "VOIDED"))
            || sale.InvoiceNumber.val();
    }

    #! Reads the invoices of a sale
    private list<hash<auto>> getParts(hash<auto> sale) {
        return getSaleInvoices(sale);
    }

    #! Returns the invoices that the search asks for
    private *list<hash<auto>> filterParts(list<hash<auto>> parts, *hash<auto> search_options) {
        if (search_options.InvoiceNumber.val()) {
            parts = select parts, $1.InvoiceNumber == search_options.InvoiceNumber;
        }
        if (search_options.Status.val()) {
            string status = getStatus(search_options.Status);
            # a paid invoice is an authorised one
            parts = select parts, $1.Status == status || (status == "AUTHORISED" && $1.Status == "PAID");
        }
        return parts;
    }

    #! Returns the number of the invoice to look for in the list of sales, if the search has one
    private *string getSearchNumber(*hash<auto> search_options) {
        return search_options.InvoiceNumber;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

#! Invoice data type
public class Cin7CoreInvoiceDataType inherits HashDataType {
    public {
        #! Field definitions
        const Fields = {
            "ID": {
                "type": StringOrNothingType,
                "display_name": "ID",
                "short_desc": "Invoice ID",
                "desc": "The unique identifier for the invoice",
            },
            "SaleID": {
                "type": StringOrNothingType,
                "display_name": "Sale ID",
                "short_desc": "Associated sale ID",
                "desc": "The sale this invoice belongs to",
            },
            "InvoiceNumber": {
                "type": StringOrNothingType,
                "display_name": "Invoice number",
                "short_desc": "Invoice number",
                "desc": "The invoice document number",
            },
            "InvoiceDate": {
                "type": DateOrNothingType,
                "display_name": "Invoice date",
                "short_desc": "Invoice date",
                "desc": "The date of the invoice",
            },
            "DueDate": {
                "type": DateOrNothingType,
                "display_name": "Due date",
                "short_desc": "Payment due date",
                "desc": "The payment due date",
            },
            "Status": {
                "type": StringOrNothingType,
                "display_name": "Status",
                "short_desc": "Invoice status",
                "desc": "The status of the invoice",
            },
            "Customer": {
                "type": StringOrNothingType,
                "display_name": "Customer",
                "short_desc": "Customer name",
                "desc": "The customer for this invoice",
            },
            "Total": {
                "type": FloatOrNothingType,
                "display_name": "Total",
                "short_desc": "Total amount",
                "desc": "The total amount of the invoice",
            },
            "TotalTax": {
                "type": FloatOrNothingType,
                "display_name": "Total tax",
                "short_desc": "Total tax",
                "desc": "The total tax on the invoice",
            },
            "AmountPaid": {
                "type": FloatOrNothingType,
                "display_name": "Amount paid",
                "short_desc": "Amount paid",
                "desc": "The amount that has been paid",
            },
            "Balance": {
                "type": FloatOrNothingType,
                "display_name": "Balance",
                "short_desc": "Balance due",
                "desc": "The remaining balance due",
            },
            "Lines": {
                "type": new ListDataType("Lines", new Cin7CoreSaleLineItemDataType(), True),
                "display_name": "Lines",
                "short_desc": "Invoice lines",
                "desc": "The line items on the invoice",
            },
        };
    }

    #! Creates the object
    constructor() : HashDataType("Cin7CoreInvoiceDataType") {
        addQoreFields(Fields);
    }
}

} # namespace Cin7CoreDataProvider
