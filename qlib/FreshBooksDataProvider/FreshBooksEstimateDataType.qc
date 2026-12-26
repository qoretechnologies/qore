# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FreshBooksDataProvider module definition

/*  FreshBooksEstimateDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FreshBooksDataProvider module
public namespace FreshBooksDataProvider {

#! FreshBooks estimate record type
public class FreshBooksEstimateDataType inherits HashDataType {
    public {
        #! Field definitions for FreshBooks estimates
        const Fields = {
            "id": {
                "type": SoftIntType,
                "display_name": "ID",
                "short_desc": "The estimate ID",
                "desc": "The unique identifier of the estimate",
            },
            "estimateid": {
                "type": SoftIntType,
                "display_name": "Estimate ID",
                "short_desc": "The internal estimate ID",
                "desc": "The internal estimate ID",
            },
            "estimate_number": {
                "type": StringOrNothingType,
                "display_name": "Estimate number",
                "short_desc": "The estimate number",
                "desc": "The estimate number for reference",
            },
            "customerid": {
                "type": SoftIntType,
                "display_name": "Customer ID",
                "short_desc": "The customer ID",
                "desc": "The ID of the customer the estimate is for",
            },
            "create_date": {
                "type": StringOrNothingType,
                "display_name": "Create date",
                "short_desc": "The creation date",
                "desc": "The date the estimate was created (YYYY-MM-DD format)",
            },
            "currency_code": {
                "type": StringOrNothingType,
                "display_name": "Currency code",
                "short_desc": "The currency code",
                "desc": "The ISO 4217 currency code for the estimate",
            },
            "status": {
                "type": IntOrNothingType,
                "display_name": "Status",
                "short_desc": "The estimate status",
                "desc": "The status of the estimate",
            },
            "amount": {
                "type": AutoHashType,
                "display_name": "Amount",
                "short_desc": "The total amount",
                "desc": "The total amount of the estimate (hash with `amount` and `code` keys)",
            },
            "notes": {
                "type": StringOrNothingType,
                "display_name": "Notes",
                "short_desc": "The estimate notes",
                "desc": "Notes displayed on the estimate",
            },
            "terms": {
                "type": StringOrNothingType,
                "display_name": "Terms",
                "short_desc": "The estimate terms",
                "desc": "The terms displayed on the estimate",
            },
            "po_number": {
                "type": StringOrNothingType,
                "display_name": "PO number",
                "short_desc": "The purchase order number",
                "desc": "The purchase order number associated with the estimate",
            },
            "vis_state": {
                "type": IntOrNothingType,
                "display_name": "Visibility state",
                "short_desc": "The visibility state",
                "allowed_values": (
                    <AllowedValueInfo>{"value": 0, "desc": "Active"},
                    <AllowedValueInfo>{"value": 1, "desc": "Deleted"},
                    <AllowedValueInfo>{"value": 2, "desc": "Archived"},
                ),
                "desc": "The visibility state of the estimate",
            },
        };
    }

    #! Creates the type
    constructor() {
        addQoreFields(Fields);
        # a reply can have fields that the type does not name: the service can add one at any time
        setDefaultOtherFieldType(AbstractDataProviderType::get(AutoType));
    }
}

#! FreshBooks estimate create request type
public class FreshBooksEstimateCreateDataType inherits HashDataType {
    public {
        #! Field definitions for creating estimates
        const Fields = FreshBooksDataProviderBase::AccountIdField + {
            "customerid": {
                "type": IntType,
                "display_name": "Customer ID",
                "short_desc": "The customer ID (required)",
                "desc": "The ID of the customer the estimate is for",
                "required": True,
            },
            "estimate_number": {
                "type": StringOrNothingType,
                "display_name": "Estimate number",
                "short_desc": "The estimate number",
                "desc": "The estimate number for reference",
            },
            "create_date": {
                "type": StringOrNothingType,
                "display_name": "Create date",
                "short_desc": "The creation date",
                "desc": "The date the estimate was created (YYYY-MM-DD format)",
            },
            "currency_code": {
                "type": StringOrNothingType,
                "display_name": "Currency code",
                "short_desc": "The currency code",
                "desc": "The ISO 4217 currency code for the estimate",
            },
            "notes": {
                "type": StringOrNothingType,
                "display_name": "Notes",
                "short_desc": "The estimate notes",
                "desc": "Notes to display on the estimate",
            },
            "terms": {
                "type": StringOrNothingType,
                "display_name": "Terms",
                "short_desc": "The estimate terms",
                "desc": "The terms to display on the estimate",
            },
            "po_number": {
                "type": StringOrNothingType,
                "display_name": "PO number",
                "short_desc": "The purchase order number",
                "desc": "The purchase order number to associate with the estimate",
            },
            "lines": {
                "type": new ListDataType("EstimateLineList", new FreshBooksInvoiceLineDataType(), True),
                "display_name": "Line items",
                "short_desc": "Estimate line items",
                "desc": "List of estimate line items",
            },
        };
    }

    #! Creates the type
    constructor() {
        addQoreFields(Fields);
    }
}

#! FreshBooks estimate update request type
public class FreshBooksEstimateUpdateDataType inherits HashDataType {
    public {
        #! Field definitions for updating estimates
        const Fields = FreshBooksDataProviderBase::AccountIdField + {
            "id": {
                "type": IntType,
                "display_name": "ID",
                "short_desc": "The estimate ID (required)",
                "desc": "The unique identifier of the estimate to update",
                "required": True,
            },
            "customerid": {
                "type": IntOrNothingType,
                "display_name": "Customer ID",
                "short_desc": "The customer ID",
                "desc": "The ID of the customer the estimate is for",
            },
            "estimate_number": {
                "type": StringOrNothingType,
                "display_name": "Estimate number",
                "short_desc": "The estimate number",
                "desc": "The estimate number for reference",
            },
            "create_date": {
                "type": StringOrNothingType,
                "display_name": "Create date",
                "short_desc": "The creation date",
                "desc": "The date of the estimate (YYYY-MM-DD format)",
            },
            "currency_code": {
                "type": StringOrNothingType,
                "display_name": "Currency code",
                "short_desc": "The currency code",
                "desc": "The ISO 4217 currency code for the estimate",
            },
            "notes": {
                "type": StringOrNothingType,
                "display_name": "Notes",
                "short_desc": "The estimate notes",
                "desc": "Notes to display on the estimate",
            },
            "terms": {
                "type": StringOrNothingType,
                "display_name": "Terms",
                "short_desc": "The estimate terms",
                "desc": "The terms to display on the estimate",
            },
            "po_number": {
                "type": StringOrNothingType,
                "display_name": "PO number",
                "short_desc": "The purchase order number",
                "desc": "The purchase order number to associate with the estimate",
            },
            "lines": {
                "type": new ListDataType("EstimateLineList", new FreshBooksInvoiceLineDataType(), True),
                "display_name": "Line items",
                "short_desc": "Estimate line items",
                "desc": "List of line items (replaces existing lines - include ALL desired lines)",
            },
        };
    }

    #! Creates the type
    constructor() {
        addQoreFields(Fields);
    }
}

} # namespace FreshBooksDataProvider
