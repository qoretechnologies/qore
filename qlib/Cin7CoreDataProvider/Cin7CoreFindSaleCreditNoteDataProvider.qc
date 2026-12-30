# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Cin7CoreDataProvider module definition

/*  Cin7CoreFindSaleCreditNoteDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Cin7Core sale credit notes collection data provider
public class Cin7CoreFindSaleCreditNoteDataProvider inherits Cin7CoreSalePartsDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "find-sale-credit-note",
            "desc": "Cin7Core sale credit notes data provider - find credit notes for sales",
            "type": "Cin7CoreFindSaleCreditNoteDataProvider",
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
            "CreditNoteNumber": <DataProviderOptionInfo>{
                "display_name": "Credit note number",
                "short_desc": "Filter by credit note number",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Return a specific credit note by number",
                "preselected": True,
            },
            "Status": <DataProviderOptionInfo>{
                "display_name": "Status",
                "short_desc": "Filter by status",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "Filter credit notes by status",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "Draft", "desc": "Draft credit note"},
                    <AllowedValueInfo>{"value": "Authorized", "desc": "Authorized credit note"},
                    <AllowedValueInfo>{"value": "Void", "desc": "Voided credit note"},
                ),
            },
            "ModifiedSince": ModifiedSinceOption,
            "Page": PageOption,
            "Limit": LimitOption,
        };
    }

    private {
        #! Record type
        static Cin7CoreCreditNoteDataType recordType();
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
        return "find-sale-credit-note";
    }

    #! Returns the provider description
    *string getDesc() {
        return "Cin7Core sale credit notes data provider - find credit notes for sales";
    }

    #! Returns the record type
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return recordType.getFields();
    }

    #! Returns @ref True if a sale of the list has credit notes
    private bool hasParts(hash<auto> sale) {
        return inlist(sale.CreditNoteStatus, ("DRAFT", "AUTHORISED", "VOIDED")) || sale.CreditNoteNumber.val();
    }

    #! Reads the credit notes of a sale
    private list<hash<auto>> getParts(hash<auto> sale) {
        return getSaleCreditNotes(sale);
    }

    #! Returns the credit notes that the search asks for
    private *list<hash<auto>> filterParts(list<hash<auto>> parts, *hash<auto> search_options) {
        if (search_options.CreditNoteNumber.val()) {
            parts = select parts, $1.CreditNoteNumber == search_options.CreditNoteNumber;
        }
        if (search_options.Status.val()) {
            parts = select parts, $1.Status == getStatus(search_options.Status);
        }
        return parts;
    }

    #! Returns the number of the credit note to look for in the list of sales, if the search has one
    private *string getSearchNumber(*hash<auto> search_options) {
        return search_options.CreditNoteNumber;
    }

    #! Returns static provider info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

#! Credit note data type
public class Cin7CoreCreditNoteDataType inherits HashDataType {
    public {
        #! Field definitions
        const Fields = {
            "ID": {
                "type": StringOrNothingType,
                "display_name": "ID",
                "short_desc": "Credit note ID",
                "desc": "The unique identifier for the credit note",
            },
            "SaleID": {
                "type": StringOrNothingType,
                "display_name": "Sale ID",
                "short_desc": "Associated sale ID",
                "desc": "The sale this credit note belongs to",
            },
            "CreditNoteNumber": {
                "type": StringOrNothingType,
                "display_name": "Credit note number",
                "short_desc": "Credit note number",
                "desc": "The credit note document number",
            },
            "CreditNoteDate": {
                "type": DateOrNothingType,
                "display_name": "Credit note date",
                "short_desc": "Credit note date",
                "desc": "The date of the credit note",
            },
            "Status": {
                "type": StringOrNothingType,
                "display_name": "Status",
                "short_desc": "Credit note status",
                "desc": "The status of the credit note",
            },
            "Customer": {
                "type": StringOrNothingType,
                "display_name": "Customer",
                "short_desc": "Customer name",
                "desc": "The customer for this credit note",
            },
            "Total": {
                "type": FloatOrNothingType,
                "display_name": "Total",
                "short_desc": "Total amount",
                "desc": "The total amount of the credit note",
            },
            "TotalTax": {
                "type": FloatOrNothingType,
                "display_name": "Total tax",
                "short_desc": "Total tax",
                "desc": "The total tax on the credit note",
            },
            "Lines": {
                "type": new ListDataType("Lines", new Cin7CoreSaleLineItemDataType(), True),
                "display_name": "Lines",
                "short_desc": "Credit note lines",
                "desc": "The line items on the credit note",
            },
        };
    }

    #! Creates the object
    constructor() : HashDataType("Cin7CoreCreditNoteDataType") {
        addQoreFields(Fields);
    }
}

} # namespace Cin7CoreDataProvider
