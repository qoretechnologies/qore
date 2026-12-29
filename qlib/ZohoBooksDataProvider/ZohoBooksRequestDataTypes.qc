# -*- mode: qore; indent-tabs-mode: nil -*-
#! Zoho Books types of the requests that create or update a record

/*  ZohoBooksRequestDataTypes.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ZohoBooksDataProvider module
public namespace ZohoBooksDataProvider {

#! The type of a date in a request: the API takes the text \c "YYYY-MM-DD"
/** Takes a date value or a text with a date; a value with a time and a time zone gives the date in that time zone

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksDateDataType inherits QoreStringDataTypeBase {
    #! Creates the type
    /** @param base_type the base type: \c StringType, or \c StringOrNothingType if the date is optional
    */
    constructor(Type base_type = StringType) : QoreStringDataTypeBase(base_type) {
    }

    #! Returns the date as the text \c "YYYY-MM-DD"
    /** @param value the date

        @return the date as text, or @ref nothing if there is none and the date is optional

        @throw TYPE-VALUE-ERROR the value is not a calendar date from 2000 to 2100
    */
    auto acceptsValue(auto value) {
        if (value.typeCode() == NT_STRING) {
            trim value;
            # the text "0" is false, too
            if (!value.val()) {
                remove value;
            }
        }
        if (!exists value || value === NULL) {
            return QoreStringDataTypeBase::acceptsValue(NOTHING);
        }
        date day;
        switch (value.typeCode()) {
            case NT_DATE:
                day = value;
                break;
            case NT_STRING:
                try {
                    day = date(value);
                } catch (hash<ExceptionInfo> ex) {
                    throw "TYPE-VALUE-ERROR", sprintf("%y is not a date: %s", value, ex.desc);
                }
                break;
            default:
                # a soft date type takes a number as the seconds since 1970, so 20261226 would be a day in 1970
                throw "TYPE-VALUE-ERROR", sprintf("a date or a text is expected, ex: \"2026-12-26\"; got type %y",
                    value.type());
        }
        if (day.relative()) {
            throw "TYPE-VALUE-ERROR", "a calendar date is expected, not a duration";
        }
        if (day.years() < 2000 || day.years() > 2100) {
            throw "TYPE-VALUE-ERROR", sprintf("a date from 2000 to 2100 is expected; got year %d", day.years());
        }
        return day.format("YYYY-MM-DD");
    }
}

#! The type of a discount in a request: an amount or a percentage
/** A percentage is sent as text, ex: \c "10%"; an amount as a number, or as text where the API takes a text.
    A discount of 0 is sent, too: it takes the discount away in an update

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksDiscountDataType inherits QoreStringDataTypeBase {
    private {
        #! If an amount is sent as text
        bool amount_as_text;
    }

    #! Creates the type
    /** @param amount_as_text if an amount is sent as text
    */
    constructor(bool amount_as_text = False) : QoreStringDataTypeBase(SoftStringOrNothingType) {
        self.amount_as_text = amount_as_text;
    }

    #! Returns the discount: a number or a text for an amount, a text for a percentage
    /** @param value the discount

        @return the discount, or @ref nothing if there is none

        @throw TYPE-VALUE-ERROR the value is neither a number nor a percentage
    */
    auto acceptsValue(auto value) {
        switch (value.typeCode()) {
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                if (value < 0) {
                    throw "TYPE-VALUE-ERROR", sprintf("an amount or a percentage is expected, ex: \"10%%\"; got %y",
                        value);
                }
                if (!amount_as_text) {
                    return value;
                }
                return value.typeCode() == NT_FLOAT ? getFloatText(value) : value.toString();
        }
        *string text = QoreStringDataTypeBase::acceptsValue(value);
        text = trim(text ?? "");
        # the text "0" is false, too, but it is an amount
        if (!text.val()) {
            return;
        }
        *string percentage = (text =~ x/^([0-9]+(?:\.[0-9]+)?)\s*%$/)[0];
        if (exists percentage) {
            return percentage + "%";
        }
        if (text !~ /^[0-9]+(\.[0-9]+)?$/) {
            throw "TYPE-VALUE-ERROR", sprintf("an amount or a percentage is expected, ex: \"10%%\"; got %y", text);
        }
        return amount_as_text ? text : text.toFloat();
    }

    #! Returns a number as text with all its digits and without an exponent
    /** A float has 15 digits that are exact; \c toString() gives nine of them, and an exponent for a large number and
        for a small one

        @param value the number

        @return the number as text, ex: \c "123456789012.12"
    */
    static string getFloatText(float value) {
        return sprintf("%.15g", value).toNumber().toString();
    }
}

#! Base class for the types of the requests that create or update a record
/** A field without a value is left out of the request, and so is a line without one, so that an empty text does not
    become the number 0, and a required field without a value is refused; so an update does not clear a field

    A request refuses a field that its type does not have.  A part of a request, such as a line item, an address, a
    contact person, or a custom field, accepts other fields of the API and sends them without a check; the fields that
    the type of the part has are checked

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksRequestDataType inherits HashDataType {
    #! Creates the type
    /** @param name the name of the type
        @param fields the definitions of the fields
        @param organization \c True for a request, which has the organization, too, and refuses other fields; \c False
        for a part of a request, such as a line item, which accepts other fields of the API and sends them without a
        check
    */
    constructor(string name, hash<auto> fields, bool organization = False) : HashDataType(name) {
        if (organization) {
            fields = ZohoBooksDataProviderBase::OrganizationIdField + fields;
        } else {
            setDefaultOtherFieldType(AbstractDataProviderTypeMap."any");
        }
        addQoreFields(fields);
    }

    #! Returns the request with the values that the fields accept
    /** @param value the values of the request

        @return the values of the fields that have one

        @throw MISSING-VALUE-ERROR a required field has no value
        @throw TYPE-VALUE-ERROR a value is not accepted, or the request has a field that the type does not have
    */
    auto acceptsValue(auto value) {
        if (value.typeCode() == NT_HASH) {
            hash<auto> given = {};
            foreach hash<auto> i in (value.pairIterator()) {
                if (!hasValue(i.value)) {
                    continue;
                }
                switch (i.value.typeCode()) {
                    case NT_STRING:
                        # an ID is copied from a page or another step; it has no whitespace
                        given{i.key} = i.key =~ /_id$/ ? trim(i.value) : i.value;
                        break;
                    case NT_LIST:
                        # a line without a value is left out, too; the type of the list refuses an ID without one
                        given{i.key} = map $1, i.value, $1.typeCode() != NT_HASH || hasValue($1);
                        break;
                    default:
                        given{i.key} = i.value;
                        break;
                }
            }
            value = given;
        }
        return HashDataType::acceptsValue(value);
    }

    #! Returns @ref False for no value, @ref null, a text with nothing but whitespace, and a list or hash without values
    private static bool hasValue(auto value) {
        switch (value.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
                return False;
            case NT_STRING:
                return trim(value).val();
            case NT_LIST:
            case NT_HASH:
                foreach auto element in (value.typeCode() == NT_HASH ? value.values() : value) {
                    if (ZohoBooksRequestDataType::hasValue(element)) {
                        return True;
                    }
                }
                return False;
        }
        return True;
    }
}

#! A line item of an invoice
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksInvoiceLineItemRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "item_id": {
                "display_name": "Item ID",
                "short_desc": "Item identifier",
                "desc": "The ID of the item",
                "type": SoftStringType,
                "required": True,
            },
            "name": {
                "display_name": "Name",
                "short_desc": "Name of the line item",
                "desc": "The name of the line item",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Description of the line item",
                "desc": "Description of the line item",
                "type": SoftStringOrNothingType,
            },
            "quantity": {
                "display_name": "Quantity",
                "short_desc": "Quantity of items",
                "desc": "The quantity of items",
                "type": SoftFloatOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "The unit of measurement (e.g., pcs, hrs, kg)",
                "type": SoftStringOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount applied to this line item",
                "type": new ZohoBooksDiscountDataType(),
            },
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
            "project_id": {
                "display_name": "Project ID",
                "short_desc": "Associated project",
                "desc": "The project ID this line item is associated with",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksInvoiceLineItemRequest", Fields) {
    }
}

#! A line item of a bill that is created
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksBillLineItemRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "item_id": {
                "display_name": "Item ID",
                "short_desc": "Item identifier",
                "desc": "The ID of the item",
                "type": SoftStringOrNothingType,
            },
            "name": {
                "display_name": "Name",
                "short_desc": "Name of the line item",
                "desc": "The name of the line item",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Description of the line item",
                "desc": "Description of the line item",
                "type": SoftStringOrNothingType,
            },
            "account_id": {
                "display_name": "Account ID",
                "short_desc": "The account ID for this line item",
                "desc": "The account ID for this line item",
                "type": SoftStringOrNothingType,
            },
            "quantity": {
                "display_name": "Quantity",
                "short_desc": "Quantity of items",
                "desc": "The quantity of items",
                "type": SoftFloatOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "The unit of measurement (e.g., pcs, hrs, kg)",
                "type": SoftStringOrNothingType,
            },
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksBillLineItemRequest", Fields) {
    }
}

#! A line item of a bill that is updated
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateBillLineItemRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "line_item_id": {
                "display_name": "Line item ID",
                "short_desc": "ID of an existing line item to update",
                "desc": "ID of an existing line item to update",
                "type": SoftStringOrNothingType,
            },
            "item_id": {
                "display_name": "Item ID",
                "short_desc": "Item identifier",
                "desc": "The ID of the item",
                "type": SoftStringOrNothingType,
            },
            "name": {
                "display_name": "Name",
                "short_desc": "Name of the line item",
                "desc": "The name of the line item",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Description of the line item",
                "desc": "Description of the line item",
                "type": SoftStringOrNothingType,
            },
            "account_id": {
                "display_name": "Account ID",
                "short_desc": "The account ID for this line item",
                "desc": "The account ID for this line item",
                "type": SoftStringOrNothingType,
            },
            "quantity": {
                "display_name": "Quantity",
                "short_desc": "Quantity of items",
                "desc": "The quantity of items",
                "type": SoftFloatOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "The unit of measurement (e.g., pcs, hrs, kg)",
                "type": SoftStringOrNothingType,
            },
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateBillLineItemRequest", Fields) {
    }
}

#! A line item of an estimate that is created
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksEstimateLineItemRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "item_id": {
                "display_name": "Item ID",
                "short_desc": "Item identifier",
                "desc": "The ID of the item",
                "type": SoftStringOrNothingType,
            },
            "name": {
                "display_name": "Name",
                "short_desc": "Name of the line item",
                "desc": "The name of the line item",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Description of the line item",
                "desc": "Description of the line item",
                "type": SoftStringOrNothingType,
            },
            "quantity": {
                "display_name": "Quantity",
                "short_desc": "Quantity of items",
                "desc": "The quantity of items",
                "type": SoftFloatOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "The unit of measurement (e.g., pcs, hrs, kg)",
                "type": SoftStringOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount applied to this line item",
                "type": new ZohoBooksDiscountDataType(),
            },
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksEstimateLineItemRequest", Fields) {
    }
}

#! A line item of an estimate that is updated
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateEstimateLineItemRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "line_item_id": {
                "display_name": "Line item ID",
                "short_desc": "ID of an existing line item to update",
                "desc": "ID of an existing line item to update",
                "type": SoftStringOrNothingType,
            },
            "item_id": {
                "display_name": "Item ID",
                "short_desc": "Item identifier",
                "desc": "The ID of the item",
                "type": SoftStringOrNothingType,
            },
            "name": {
                "display_name": "Name",
                "short_desc": "Name of the line item",
                "desc": "The name of the line item",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Description of the line item",
                "desc": "Description of the line item",
                "type": SoftStringOrNothingType,
            },
            "quantity": {
                "display_name": "Quantity",
                "short_desc": "Quantity of items",
                "desc": "The quantity of items",
                "type": SoftFloatOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "The unit of measurement (e.g., pcs, hrs, kg)",
                "type": SoftStringOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount applied to this line item",
                "type": new ZohoBooksDiscountDataType(),
            },
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateEstimateLineItemRequest", Fields) {
    }
}

#! A line item of a sales order that is created
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksSalesOrderLineItemRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "item_id": {
                "display_name": "Item ID",
                "short_desc": "Item identifier",
                "desc": "The ID of the item",
                "type": SoftStringOrNothingType,
            },
            "name": {
                "display_name": "Name",
                "short_desc": "Name of the line item",
                "desc": "The name of the line item",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Description of the line item",
                "desc": "Description of the line item",
                "type": SoftStringOrNothingType,
            },
            "quantity": {
                "display_name": "Quantity",
                "short_desc": "Quantity of items",
                "desc": "The quantity of items",
                "type": SoftFloatOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "The unit of measurement (e.g., pcs, hrs, kg)",
                "type": SoftStringOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount applied to this line item",
                "type": new ZohoBooksDiscountDataType(True),
            },
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
            "project_id": {
                "display_name": "Project ID",
                "short_desc": "Associated project",
                "desc": "The project ID this line item is associated with",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksSalesOrderLineItemRequest", Fields) {
    }
}

#! A line item of a sales order that is updated
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateSalesOrderLineItemRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "line_item_id": {
                "display_name": "Line item ID",
                "short_desc": "ID of an existing line item to update",
                "desc": "ID of an existing line item to update",
                "type": SoftStringOrNothingType,
            },
            "item_id": {
                "display_name": "Item ID",
                "short_desc": "Item identifier",
                "desc": "The ID of the item",
                "type": SoftStringOrNothingType,
            },
            "name": {
                "display_name": "Name",
                "short_desc": "Name of the line item",
                "desc": "The name of the line item",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Description of the line item",
                "desc": "Description of the line item",
                "type": SoftStringOrNothingType,
            },
            "quantity": {
                "display_name": "Quantity",
                "short_desc": "Quantity of items",
                "desc": "The quantity of items",
                "type": SoftFloatOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "The unit of measurement (e.g., pcs, hrs, kg)",
                "type": SoftStringOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount applied to this line item",
                "type": new ZohoBooksDiscountDataType(True),
            },
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
            "project_id": {
                "display_name": "Project ID",
                "short_desc": "Associated project",
                "desc": "The project ID this line item is associated with",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateSalesOrderLineItemRequest", Fields) {
    }
}

#! A contact person of a contact that is created
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksContactPersonRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "salutation": {
                "display_name": "Salutation",
                "short_desc": "Salutation",
                "desc": "Salutation",
                "type": SoftStringOrNothingType,
            },
            "first_name": {
                "display_name": "First name",
                "short_desc": "First name of the contact person",
                "desc": "First name of the contact person",
                "type": SoftStringOrNothingType,
            },
            "last_name": {
                "display_name": "Last name",
                "short_desc": "Last name of the contact person",
                "desc": "Last name of the contact person",
                "type": SoftStringOrNothingType,
            },
            "email": {
                "display_name": "Email",
                "short_desc": "Email address",
                "desc": "Email address",
                "type": SoftStringOrNothingType,
            },
            "phone": {
                "display_name": "Phone",
                "short_desc": "Phone number",
                "desc": "Phone number",
                "type": SoftStringOrNothingType,
            },
            "mobile": {
                "display_name": "Mobile",
                "short_desc": "Mobile phone number",
                "desc": "Mobile phone number",
                "type": SoftStringOrNothingType,
            },
            "designation": {
                "display_name": "Designation",
                "short_desc": "Designation",
                "desc": "Designation",
                "type": SoftStringOrNothingType,
            },
            "department": {
                "display_name": "Department",
                "short_desc": "Department",
                "desc": "Department",
                "type": SoftStringOrNothingType,
            },
            "is_primary_contact": {
                "display_name": "Primary contact",
                "short_desc": "Primary contact person",
                "desc": "Primary contact person",
                "type": SoftBoolOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksContactPersonRequest", Fields) {
    }
}

#! A contact person of a contact that is updated
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateContactPersonRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "contact_person_id": {
                "display_name": "Contact person ID",
                "short_desc": "The contact person to update",
                "desc": "The contact person to update",
                "type": SoftStringOrNothingType,
            },
            "salutation": {
                "display_name": "Salutation",
                "short_desc": "Salutation",
                "desc": "Salutation",
                "type": SoftStringOrNothingType,
            },
            "first_name": {
                "display_name": "First name",
                "short_desc": "First name of the contact person",
                "desc": "First name of the contact person",
                "type": SoftStringOrNothingType,
            },
            "last_name": {
                "display_name": "Last name",
                "short_desc": "Last name of the contact person",
                "desc": "Last name of the contact person",
                "type": SoftStringOrNothingType,
            },
            "email": {
                "display_name": "Email",
                "short_desc": "Email address",
                "desc": "Email address",
                "type": SoftStringOrNothingType,
            },
            "phone": {
                "display_name": "Phone",
                "short_desc": "Phone number",
                "desc": "Phone number",
                "type": SoftStringOrNothingType,
            },
            "mobile": {
                "display_name": "Mobile",
                "short_desc": "Mobile phone number",
                "desc": "Mobile phone number",
                "type": SoftStringOrNothingType,
            },
            "designation": {
                "display_name": "Designation",
                "short_desc": "Designation",
                "desc": "Designation",
                "type": SoftStringOrNothingType,
            },
            "department": {
                "display_name": "Department",
                "short_desc": "Department",
                "desc": "Department",
                "type": SoftStringOrNothingType,
            },
            "is_primary_contact": {
                "display_name": "Primary contact",
                "short_desc": "Primary contact person",
                "desc": "Primary contact person",
                "type": SoftBoolOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateContactPersonRequest", Fields) {
    }
}

#! An address of a contact
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksAddressRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "attention": {
                "display_name": "Attention to",
                "short_desc": "Attention to",
                "desc": "Attention to",
                "type": SoftStringOrNothingType,
            },
            "address": {
                "display_name": "Address",
                "short_desc": "Street address",
                "desc": "Street address",
                "type": SoftStringOrNothingType,
            },
            "street2": {
                "display_name": "Street 2",
                "short_desc": "Street address line 2",
                "desc": "Street address line 2",
                "type": SoftStringOrNothingType,
            },
            "city": {
                "display_name": "City",
                "short_desc": "City name",
                "desc": "City name",
                "type": SoftStringOrNothingType,
            },
            "state": {
                "display_name": "State or province",
                "short_desc": "State or province",
                "desc": "State or province",
                "type": SoftStringOrNothingType,
            },
            "zip": {
                "display_name": "ZIP",
                "short_desc": "ZIP or postal code",
                "desc": "ZIP or postal code",
                "type": SoftStringOrNothingType,
            },
            "country": {
                "display_name": "Country",
                "short_desc": "Country name",
                "desc": "Country name",
                "type": SoftStringOrNothingType,
            },
            "phone": {
                "display_name": "Phone",
                "short_desc": "Phone number",
                "desc": "Phone number",
                "type": SoftStringOrNothingType,
            },
            "fax": {
                "display_name": "Fax",
                "short_desc": "Fax number",
                "desc": "Fax number",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksAddressRequest", Fields) {
    }
}

#! An invoice that a payment is for
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksPaymentInvoiceRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "invoice_id": {
                "display_name": "Invoice ID",
                "short_desc": "Invoice identifier",
                "desc": "The ID of the invoice",
                "type": SoftStringType,
                "required": True,
            },
            "amount_applied": {
                "display_name": "Amount applied",
                "short_desc": "Amount to apply to the invoice",
                "desc": "The amount being applied to the invoice",
                "type": SoftFloatType,
                "required": True,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksPaymentInvoiceRequest", Fields) {
    }
}

#! The value of a custom field
/** Other fields of the API are accepted and sent without a check

    @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksCustomFieldRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "customfield_id": {
                "display_name": "Custom field ID",
                "short_desc": "Custom field ID",
                "desc": "Custom field ID",
                "type": SoftStringOrNothingType,
            },
            "label": {
                "display_name": "Label",
                "short_desc": "Custom field label",
                "desc": "Custom field label",
                "type": SoftStringOrNothingType,
            },
            "value": {
                "display_name": "Value",
                "short_desc": "Custom field value",
                "desc": "Custom field value",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksCustomFieldRequest", Fields) {
    }
}

#! The request type for creating an invoice
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksCreateInvoiceRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "customer_id": {
                "display_name": "Customer ID",
                "short_desc": "Customer identifier",
                "desc": "The customer for the invoice",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Invoice line items",
                "desc": "The line items on the invoice. Other fields of the API can be given here, too; they are "
                    "sent without a check.",
                "type": new SoftListDataType(new ZohoBooksInvoiceLineItemRequestDataType(), False),
                "required": True,
            },
            "date": {
                "display_name": "Invoice date",
                "short_desc": "Date of the invoice",
                "desc": "The date of the invoice (`YYYY-MM-DD` format)",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "due_date": {
                "display_name": "Due date",
                "short_desc": "Payment due date",
                "desc": "The date payment is due (`YYYY-MM-DD` format)",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "PO number or external reference",
                "desc": "External reference such as purchase order number or contract number",
                "type": SoftStringOrNothingType,
            },
            "payment_terms": {
                "display_name": "Payment terms",
                "short_desc": "Payment terms (days)",
                "desc": "Payment terms in days (e.g., 30 for Net 30)",
                "type": SoftIntOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount applied to the invoice (amount or percentage)",
                "type": new ZohoBooksDiscountDataType(),
            },
            "discount_type": {
                "display_name": "Discount type",
                "short_desc": "Type of discount",
                "desc": "Whether discount applies to entire invoice or per line item",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "entity_level", "desc": "Discount on entire invoice"},
                    <AllowedValueInfo>{"value": "item_level", "desc": "Discount per line item"},
                ),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Invoice notes",
                "desc": "Notes added to the invoice (visible to customer)",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions for the invoice",
                "type": SoftStringOrNothingType,
            },
            "salesperson_name": {
                "display_name": "Salesperson",
                "short_desc": "Name of salesperson",
                "desc": "Name of the salesperson associated with this invoice",
                "type": SoftStringOrNothingType,
            },
            "template_id": {
                "display_name": "Template",
                "short_desc": "PDF template ID",
                "desc": "ID of the PDF template to use for this invoice",
                "type": SoftStringOrNothingType,
            },
            "invoice_number": {
                "display_name": "Invoice number",
                "short_desc": "Custom invoice number",
                "desc": "Custom invoice number (auto-generated if not provided)",
                "type": SoftStringOrNothingType,
            },
            "is_discount_before_tax": {
                "display_name": "Discount before tax",
                "short_desc": "Apply discount before tax",
                "desc": "Whether to apply discount before calculating tax",
                "type": SoftBoolOrNothingType,
            },
            "shipping_charge": {
                "display_name": "Shipping charge",
                "short_desc": "Shipping charges",
                "desc": "Shipping charges on the invoice",
                "type": SoftFloatOrNothingType,
            },
            "adjustment": {
                "display_name": "Adjustment",
                "short_desc": "Adjustment amount",
                "desc": "Any adjustment to the invoice total",
                "type": SoftFloatOrNothingType,
            },
            "adjustment_description": {
                "display_name": "Adjustment description",
                "short_desc": "Description of adjustment",
                "desc": "Description for the adjustment",
                "type": SoftStringOrNothingType,
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoBooksCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksCreateInvoiceRequest", Fields, True) {
    }
}

#! The request type for updating an invoice
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateInvoiceRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "invoice_id": {
                "display_name": "Invoice ID",
                "short_desc": "The invoice to update",
                "desc": "The invoice to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "invoices",
                "depends_on": ("organization_id",),
            },
            "customer_id": {
                "display_name": "Customer ID",
                "short_desc": "Customer identifier",
                "desc": "The customer for the invoice",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Invoice line items",
                "desc": "The line items on the invoice (replaces existing line items if provided). Other fields of "
                    "the API can be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoBooksInvoiceLineItemRequestDataType(), False),
                "required": True,
            },
            "date": {
                "display_name": "Invoice date",
                "short_desc": "Date of the invoice",
                "desc": "The date of the invoice (`YYYY-MM-DD` format)",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "due_date": {
                "display_name": "Due date",
                "short_desc": "Payment due date",
                "desc": "The date payment is due (`YYYY-MM-DD` format)",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "PO number or external reference",
                "desc": "External reference such as purchase order number or contract number",
                "type": SoftStringOrNothingType,
            },
            "payment_terms": {
                "display_name": "Payment terms",
                "short_desc": "Payment terms (days)",
                "desc": "Payment terms in days (e.g., 30 for Net 30)",
                "type": SoftIntOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount applied to the invoice (amount or percentage)",
                "type": new ZohoBooksDiscountDataType(),
            },
            "discount_type": {
                "display_name": "Discount type",
                "short_desc": "Type of discount",
                "desc": "Whether discount applies to entire invoice or per line item",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "entity_level", "desc": "Discount on entire invoice"},
                    <AllowedValueInfo>{"value": "item_level", "desc": "Discount per line item"},
                ),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Invoice notes",
                "desc": "Notes added to the invoice (visible to customer)",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions for the invoice",
                "type": SoftStringOrNothingType,
            },
            "salesperson_name": {
                "display_name": "Salesperson",
                "short_desc": "Name of salesperson",
                "desc": "Name of the salesperson associated with this invoice",
                "type": SoftStringOrNothingType,
            },
            "template_id": {
                "display_name": "Template",
                "short_desc": "PDF template ID",
                "desc": "ID of the PDF template to use for this invoice",
                "type": SoftStringOrNothingType,
            },
            "invoice_number": {
                "display_name": "Invoice number",
                "short_desc": "Custom invoice number",
                "desc": "Custom invoice number (auto-generated if not provided)",
                "type": SoftStringOrNothingType,
            },
            "is_discount_before_tax": {
                "display_name": "Discount before tax",
                "short_desc": "Apply discount before tax",
                "desc": "Whether to apply discount before calculating tax",
                "type": SoftBoolOrNothingType,
            },
            "shipping_charge": {
                "display_name": "Shipping charge",
                "short_desc": "Shipping charges",
                "desc": "Shipping charges on the invoice",
                "type": SoftFloatOrNothingType,
            },
            "adjustment": {
                "display_name": "Adjustment",
                "short_desc": "Adjustment amount",
                "desc": "Any adjustment to the invoice total",
                "type": SoftFloatOrNothingType,
            },
            "adjustment_description": {
                "display_name": "Adjustment description",
                "short_desc": "Description of adjustment",
                "desc": "Description for the adjustment",
                "type": SoftStringOrNothingType,
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoBooksCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateInvoiceRequest", Fields, True) {
    }
}

#! The request type for creating a bill
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksCreateBillRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "vendor_id": {
                "display_name": "Vendor",
                "short_desc": "The vendor for the bill",
                "desc": "The vendor for the bill",
                "type": SoftStringType,
                "required": True,
                "ref_data": "vendors",
                "depends_on": ("organization_id",),
            },
            "bill_number": {
                "display_name": "Bill number",
                "short_desc": "Unique bill identifier",
                "desc": "A unique sequential identifier for the bill",
                "type": SoftStringType,
                "required": True,
            },
            "date": {
                "display_name": "Bill date",
                "short_desc": "Bill issue date",
                "desc": "Bill issue date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "due_date": {
                "display_name": "Due date",
                "short_desc": "Payment due date",
                "desc": "Payment due date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "External vendor reference",
                "desc": "Vendor's reference number for this bill",
                "type": SoftStringOrNothingType,
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Bill line items",
                "desc": "List of line items with fields: `item_id`, `name`, `description`, `quantity`, `rate`, "
                    "`account_id`, `tax_id`. Other fields of the API can be given here, too; they are sent without "
                    "a check.",
                "type": new SoftListDataType(new ZohoBooksBillLineItemRequestDataType(), True),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Additional notes",
                "desc": "Additional notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Payment and delivery terms",
                "desc": "Payment and delivery terms",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksCreateBillRequest", Fields, True) {
    }
}

#! The request type for updating a bill
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateBillRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "bill_id": {
                "display_name": "Bill ID",
                "short_desc": "The bill to update",
                "desc": "The bill to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "bills",
                "depends_on": ("organization_id",),
            },
            "vendor_id": {
                "display_name": "Vendor",
                "short_desc": "The vendor for the bill",
                "desc": "The vendor for the bill",
                "type": SoftStringType,
                "required": True,
                "ref_data": "vendors",
                "depends_on": ("organization_id",),
            },
            "bill_number": {
                "display_name": "Bill number",
                "short_desc": "Unique bill identifier",
                "desc": "A unique sequential identifier for the bill",
                "type": SoftStringType,
                "required": True,
            },
            "date": {
                "display_name": "Bill date",
                "short_desc": "Bill issue date",
                "desc": "Bill issue date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "due_date": {
                "display_name": "Due date",
                "short_desc": "Payment due date",
                "desc": "Payment due date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "External vendor reference",
                "desc": "Vendor's reference number for this bill",
                "type": SoftStringOrNothingType,
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Bill line items",
                "desc": "List of line items with fields: `item_id`, `name`, `description`, `quantity`, `rate`, "
                    "`account_id`, `tax_id`. Other fields of the API can be given here, too; they are sent without "
                    "a check.",
                "type": new SoftListDataType(new ZohoBooksUpdateBillLineItemRequestDataType(), True),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Additional notes",
                "desc": "Additional notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Payment and delivery terms",
                "desc": "Payment and delivery terms",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateBillRequest", Fields, True) {
    }
}

#! The request type for creating a payment
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksCreatePaymentRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer making the payment",
                "desc": "The customer making the payment",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "payment_mode": {
                "display_name": "Payment mode",
                "short_desc": "Mode of payment",
                "desc": "The mode of payment used",
                "type": SoftStringType,
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "cash", "desc": "Cash payment"},
                    <AllowedValueInfo>{"value": "check", "desc": "Check payment"},
                    <AllowedValueInfo>{"value": "creditcard", "desc": "Credit card payment"},
                    <AllowedValueInfo>{"value": "banktransfer", "desc": "Bank transfer"},
                    <AllowedValueInfo>{"value": "bankremittance", "desc": "Bank remittance"},
                    <AllowedValueInfo>{"value": "autotransaction", "desc": "Auto transaction"},
                ),
            },
            "amount": {
                "display_name": "Amount",
                "short_desc": "Payment amount",
                "desc": "Payment amount",
                "type": SoftFloatType,
                "required": True,
            },
            "date": {
                "display_name": "Payment date",
                "short_desc": "Date of payment",
                "desc": "Payment date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(),
                "required": True,
            },
            "invoices": {
                "display_name": "Invoices",
                "short_desc": "Invoices to apply payment to",
                "desc": "List of invoices with fields: `invoice_id`, `amount_applied`. Other fields of the API can "
                    "be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoBooksPaymentInvoiceRequestDataType(), False),
                "required": True,
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Transaction reference",
                "desc": "Reference number for the payment transaction",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Payment description",
                "desc": "Payment description",
                "type": SoftStringOrNothingType,
            },
            "account_id": {
                "display_name": "Deposit account",
                "short_desc": "Account to deposit payment",
                "desc": "ID of the account where the payment will be deposited",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksCreatePaymentRequest", Fields, True) {
    }
}

#! The request type for updating a payment
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdatePaymentRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "payment_id": {
                "display_name": "Payment ID",
                "short_desc": "The payment to update",
                "desc": "The payment to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "payments",
                "depends_on": ("organization_id",),
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer making the payment",
                "desc": "The customer making the payment",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "payment_mode": {
                "display_name": "Payment mode",
                "short_desc": "Mode of payment",
                "desc": "The mode of payment used",
                "type": SoftStringType,
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "cash", "desc": "Cash payment"},
                    <AllowedValueInfo>{"value": "check", "desc": "Check payment"},
                    <AllowedValueInfo>{"value": "creditcard", "desc": "Credit card payment"},
                    <AllowedValueInfo>{"value": "banktransfer", "desc": "Bank transfer"},
                    <AllowedValueInfo>{"value": "bankremittance", "desc": "Bank remittance"},
                    <AllowedValueInfo>{"value": "autotransaction", "desc": "Auto transaction"},
                ),
            },
            "amount": {
                "display_name": "Amount",
                "short_desc": "Payment amount",
                "desc": "Payment amount",
                "type": SoftFloatType,
                "required": True,
            },
            "date": {
                "display_name": "Payment date",
                "short_desc": "Date of payment",
                "desc": "Payment date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "invoices": {
                "display_name": "Invoices",
                "short_desc": "Invoices to apply payment to",
                "desc": "List of invoices with fields: `invoice_id`, `amount_applied`. Other fields of the API can "
                    "be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoBooksPaymentInvoiceRequestDataType(), False),
                "required": True,
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Transaction reference",
                "desc": "Reference number for the payment transaction",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Payment description",
                "desc": "Payment description",
                "type": SoftStringOrNothingType,
            },
            "account_id": {
                "display_name": "Deposit account",
                "short_desc": "Account to deposit payment",
                "desc": "ID of the account where the payment will be deposited",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdatePaymentRequest", Fields, True) {
    }
}

#! The request type for creating a contact
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksCreateContactRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "contact_name": {
                "display_name": "Contact name",
                "short_desc": "Name of the contact",
                "desc": "Name of the contact",
                "type": SoftStringType,
                "required": True,
            },
            "contact_type": {
                "display_name": "Contact type",
                "short_desc": "Type of contact",
                "desc": "Type of contact",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "customer", "desc": "Customer contact"},
                    <AllowedValueInfo>{"value": "vendor", "desc": "Vendor contact"},
                ),
            },
            "company_name": {
                "display_name": "Company name",
                "short_desc": "Legal company name",
                "desc": "Legal name of the company (max 200 characters)",
                "type": SoftStringOrNothingType,
            },
            "contact_persons": {
                "display_name": "Contact persons",
                "short_desc": "List of contact persons",
                "desc": "List of contact persons with fields: `salutation`, `first_name`, `last_name`, `email`, "
                    "`phone`, `mobile`, `designation`, `department`, `is_primary_contact`. Other fields of the API "
                    "can be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoBooksContactPersonRequestDataType(), True),
            },
            "website": {
                "display_name": "Website",
                "short_desc": "Contact website URL",
                "desc": "Contact website URL",
                "type": SoftStringOrNothingType,
            },
            "billing_address": {
                "display_name": "Billing address",
                "short_desc": "Billing address details",
                "desc": "Billing address with fields: `attention`, `address`, `street2`, `city`, `state`, `zip`, "
                    "`country`, `phone`, `fax`. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new ZohoBooksAddressRequestDataType().getOrNothingType(),
            },
            "shipping_address": {
                "display_name": "Shipping address",
                "short_desc": "Shipping address details",
                "desc": "Shipping address with fields: `attention`, `address`, `street2`, `city`, `state`, `zip`, "
                    "`country`, `phone`, `fax`. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new ZohoBooksAddressRequestDataType().getOrNothingType(),
            },
            "payment_terms": {
                "display_name": "Payment terms",
                "short_desc": "Payment terms in days",
                "desc": "Number of days within which payment must be made",
                "type": SoftIntOrNothingType,
            },
            "currency_id": {
                "display_name": "Currency",
                "short_desc": "Currency for transactions",
                "desc": "Currency ID for transactions with this contact",
                "type": SoftStringOrNothingType,
                "ref_data": "currencies",
                "depends_on": ("organization_id",),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Additional notes",
                "desc": "Additional notes",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksCreateContactRequest", Fields, True) {
    }
}

#! The request type for updating a contact
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateContactRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "contact_id": {
                "display_name": "Contact ID",
                "short_desc": "The contact to update",
                "desc": "The contact to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "contacts",
                "depends_on": ("organization_id",),
            },
            "contact_name": {
                "display_name": "Contact name",
                "short_desc": "Name of the contact",
                "desc": "Name of the contact",
                "type": SoftStringType,
                "required": True,
            },
            "contact_type": {
                "display_name": "Contact type",
                "short_desc": "Type of contact",
                "desc": "Type of contact",
                "type": SoftStringType,
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "customer", "desc": "Customer contact"},
                    <AllowedValueInfo>{"value": "vendor", "desc": "Vendor contact"},
                ),
            },
            "company_name": {
                "display_name": "Company name",
                "short_desc": "Legal company name",
                "desc": "Legal name of the company (max 200 characters)",
                "type": SoftStringOrNothingType,
            },
            "contact_persons": {
                "display_name": "Contact persons",
                "short_desc": "List of contact persons",
                "desc": "List of contact persons with fields: `salutation`, `first_name`, `last_name`, `email`, "
                    "`phone`, `mobile`, `designation`, `department`, `is_primary_contact`. Other fields of the API "
                    "can be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoBooksUpdateContactPersonRequestDataType(), True),
            },
            "website": {
                "display_name": "Website",
                "short_desc": "Contact website URL",
                "desc": "Contact website URL",
                "type": SoftStringOrNothingType,
            },
            "billing_address": {
                "display_name": "Billing address",
                "short_desc": "Billing address details",
                "desc": "Billing address with fields: `attention`, `address`, `street2`, `city`, `state`, `zip`, "
                    "`country`, `phone`, `fax`. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new ZohoBooksAddressRequestDataType().getOrNothingType(),
            },
            "shipping_address": {
                "display_name": "Shipping address",
                "short_desc": "Shipping address details",
                "desc": "Shipping address with fields: `attention`, `address`, `street2`, `city`, `state`, `zip`, "
                    "`country`, `phone`, `fax`. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new ZohoBooksAddressRequestDataType().getOrNothingType(),
            },
            "payment_terms": {
                "display_name": "Payment terms",
                "short_desc": "Payment terms in days",
                "desc": "Number of days within which payment must be made",
                "type": SoftIntOrNothingType,
            },
            "currency_id": {
                "display_name": "Currency",
                "short_desc": "Currency for transactions",
                "desc": "Currency ID for transactions with this contact",
                "type": SoftStringOrNothingType,
                "ref_data": "currencies",
                "depends_on": ("organization_id",),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Additional notes",
                "desc": "Additional notes",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateContactRequest", Fields, True) {
    }
}

#! The request type for creating an expense
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksCreateExpenseRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "account_id": {
                "display_name": "Account",
                "short_desc": "Expense account",
                "desc": "Expense account",
                "type": SoftStringType,
                "required": True,
            },
            "paid_through_account_id": {
                "display_name": "Payment account",
                "short_desc": "Payment account",
                "desc": "Payment account",
                "type": SoftStringType,
                "required": True,
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Expense date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(),
                "required": True,
            },
            "amount": {
                "display_name": "Amount",
                "short_desc": "Expense amount",
                "desc": "Expense amount",
                "type": SoftFloatType,
                "required": True,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Expense description",
                "desc": "Expense description",
                "type": SoftStringOrNothingType,
            },
            "vendor_id": {
                "display_name": "Vendor",
                "short_desc": "Vendor for the expense",
                "desc": "Vendor for the expense",
                "type": SoftStringOrNothingType,
                "ref_data": "vendors",
                "depends_on": ("organization_id",),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number",
                "desc": "Reference number",
                "type": SoftStringOrNothingType,
            },
            "is_billable": {
                "display_name": "Billable",
                "short_desc": "Is this expense billable",
                "desc": "Is this expense billable",
                "type": SoftBoolOrNothingType,
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "Customer to bill",
                "desc": "Customer to bill if the expense is billable",
                "type": SoftStringOrNothingType,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksCreateExpenseRequest", Fields, True) {
    }
}

#! The request type for updating an expense
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateExpenseRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "expense_id": {
                "display_name": "Expense ID",
                "short_desc": "The expense to update",
                "desc": "The expense to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "expenses",
                "depends_on": ("organization_id",),
            },
        } + ZohoBooksCreateExpenseRequestDataType::Fields;
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateExpenseRequest", Fields, True) {
    }
}

#! The request type for creating an item
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksCreateItemRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "name": {
                "display_name": "Item name",
                "short_desc": "Name of the item",
                "desc": "Name of the item",
                "type": SoftStringType,
                "required": True,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price/rate of the item",
                "desc": "Price/rate of the item",
                "type": SoftFloatType,
                "required": True,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Item description",
                "desc": "Item description",
                "type": SoftStringOrNothingType,
            },
            "sku": {
                "display_name": "SKU",
                "short_desc": "Stock keeping unit code",
                "desc": "Stock keeping unit code",
                "type": SoftStringOrNothingType,
            },
            "product_type": {
                "display_name": "Product type",
                "short_desc": "Type of product",
                "desc": "Type of product",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "goods", "desc": "Physical goods"},
                    <AllowedValueInfo>{"value": "service", "desc": "Services"},
                ),
            },
            "is_taxable": {
                "display_name": "Taxable",
                "short_desc": "Whether the item is taxable",
                "desc": "Whether the item is taxable",
                "type": SoftBoolOrNothingType,
            },
            "tax_id": {
                "display_name": "Tax",
                "short_desc": "Tax to apply",
                "desc": "Tax to apply",
                "type": SoftStringOrNothingType,
                "ref_data": "taxes",
                "depends_on": ("organization_id",),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksCreateItemRequest", Fields, True) {
    }
}

#! The request type for creating an estimate
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksCreateEstimateRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for the estimate",
                "desc": "The customer for the estimate",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Estimate line items",
                "desc": "List of line items with fields: `item_id`, `name`, `description`, `quantity`, `rate`, "
                    "`tax_id`. Other fields of the API can be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoBooksEstimateLineItemRequestDataType(), False),
                "required": True,
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Estimate date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "expiry_date": {
                "display_name": "Expiry date",
                "short_desc": "Estimate expiry date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage",
                "type": new ZohoBooksDiscountDataType(),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Customer notes",
                "desc": "Customer notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions",
                "type": SoftStringOrNothingType,
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number",
                "desc": "Reference number",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksCreateEstimateRequest", Fields, True) {
    }
}

#! The request type for updating an estimate
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateEstimateRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "estimate_id": {
                "display_name": "Estimate ID",
                "short_desc": "The estimate to update",
                "desc": "The estimate to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "estimates",
                "depends_on": ("organization_id",),
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for the estimate",
                "desc": "The customer for the estimate",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Estimate line items",
                "desc": "List of line items with fields: `item_id`, `name`, `description`, `quantity`, `rate`, "
                    "`tax_id`. Other fields of the API can be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoBooksUpdateEstimateLineItemRequestDataType(), True),
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Estimate date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "expiry_date": {
                "display_name": "Expiry date",
                "short_desc": "Estimate expiry date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage",
                "type": new ZohoBooksDiscountDataType(),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Customer notes",
                "desc": "Customer notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions",
                "type": SoftStringOrNothingType,
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number",
                "desc": "Reference number",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateEstimateRequest", Fields, True) {
    }
}

#! The request type for creating a salesorder
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksCreateSalesorderRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for the sales order",
                "desc": "The customer for the sales order",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Sales order date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "shipment_date": {
                "display_name": "Shipment date",
                "short_desc": "Expected shipment date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Sales order line items",
                "desc": "List of line items with fields: `item_id`, `name`, `description`, `quantity`, `rate`, "
                    "`tax_id`. Other fields of the API can be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoBooksSalesOrderLineItemRequestDataType(), True),
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage",
                "type": new ZohoBooksDiscountDataType(True),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Customer notes",
                "desc": "Customer notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions",
                "type": SoftStringOrNothingType,
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number",
                "desc": "Reference number",
                "type": SoftStringOrNothingType,
            },
            "delivery_method": {
                "display_name": "Delivery method",
                "short_desc": "Delivery method",
                "desc": "Delivery method",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksCreateSalesorderRequest", Fields, True) {
    }
}

#! The request type for updating a salesorder
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksUpdateSalesorderRequestDataType inherits ZohoBooksRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "salesorder_id": {
                "display_name": "Sales order ID",
                "short_desc": "The sales order to update",
                "desc": "The sales order to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "salesorders",
                "depends_on": ("organization_id",),
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for the sales order",
                "desc": "The customer for the sales order",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Sales order date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "shipment_date": {
                "display_name": "Shipment date",
                "short_desc": "Expected shipment date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoBooksDateDataType(StringOrNothingType),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Sales order line items",
                "desc": "List of line items with fields: `item_id`, `name`, `description`, `quantity`, `rate`, "
                    "`tax_id`. Other fields of the API can be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoBooksUpdateSalesOrderLineItemRequestDataType(), True),
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage",
                "type": new ZohoBooksDiscountDataType(True),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Customer notes",
                "desc": "Customer notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions",
                "type": SoftStringOrNothingType,
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number",
                "desc": "Reference number",
                "type": SoftStringOrNothingType,
            },
            "delivery_method": {
                "display_name": "Delivery method",
                "short_desc": "Delivery method",
                "desc": "Delivery method",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksRequestDataType("ZohoBooksUpdateSalesorderRequest", Fields, True) {
    }
}

#! The type of a request with nothing but the organization and the ID of a record
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksRecordRequestDataType inherits ZohoBooksRequestDataType {
    #! Creates the type
    /** @param name the name of the type
        @param field the name of the field with the ID
        @param display_name the display name of the field
        @param desc the description of the field
    */
    constructor(string name, string field, string display_name, string desc) : ZohoBooksRequestDataType(name, {
        field: {
            "display_name": display_name,
            "short_desc": desc,
            "desc": desc,
            "type": SoftStringType,
            "required": True,
        },
    }, True) {
    }
}

#! The type of an answer with nothing but a code and a message
/** @since ZohoBooksDataProvider 1.6
*/
public class ZohoBooksMessageDataType inherits ZohoBooksReplyDataType {
    public {
        #! Field definitions
        const Fields = {
            "code": {
                "display_name": "Code",
                "short_desc": "Response code",
                "desc": "Response code (0 for success)",
                "type": SoftIntType,
            },
            "message": {
                "display_name": "Message",
                "short_desc": "Response message",
                "desc": "Response message",
                "type": SoftStringType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoBooksReplyDataType("ZohoBooksMessage", Fields) {
    }
}
}
