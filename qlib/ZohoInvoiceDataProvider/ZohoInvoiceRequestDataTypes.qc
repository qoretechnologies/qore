# -*- mode: qore; indent-tabs-mode: nil -*-
#! Zoho Invoice types of the requests that create or update a record

/*  ZohoInvoiceRequestDataTypes.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ZohoInvoiceDataProvider module
public namespace ZohoInvoiceDataProvider {

#! The type of a date in a request: the API takes the text \c "YYYY-MM-DD"
/** Takes a date value or a text with a date; a value with a time and a time zone gives the date in that time zone

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceDateDataType inherits QoreStringDataTypeBase {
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

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceDiscountDataType inherits QoreStringDataTypeBase {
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

#! The type of an optional number that the API takes as text
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceNumberTextDataType inherits QoreStringDataTypeBase {
    #! Creates the type
    constructor() : QoreStringDataTypeBase(SoftStringOrNothingType) {
    }

    #! Returns the number as text with all its digits
    /** @param value the number or text

        @return the text, or @ref nothing if there is none
    */
    auto acceptsValue(auto value) {
        return QoreStringDataTypeBase::acceptsValue(value.typeCode() == NT_FLOAT
            ? ZohoInvoiceDiscountDataType::getFloatText(value)
            : value);
    }
}

#! Base class for the types of the requests that create or update a record
/** A field without a value is left out of the request, and so is a line without one, so that an empty text does not
    become the number 0, and a required field without a value is refused; so an update does not clear a field

    A request refuses a field that its type does not have.  A part of a request, such as a line item, an address, a
    contact person, or a custom field, accepts other fields of the API and sends them without a check; the fields that
    the type of the part has are checked

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceRequestDataType inherits HashDataType {
    #! Creates the type
    /** @param name the name of the type
        @param fields the definitions of the fields
        @param organization \c True for a request, which has the organization, too, and refuses other fields; \c False
        for a part of a request, such as a line item, which accepts other fields of the API and sends them without a
        check
    */
    constructor(string name, hash<auto> fields, bool organization = False) : HashDataType(name) {
        if (organization) {
            fields = ZohoInvoiceDataProviderBase::OrganizationIdField + fields;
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
                    if (ZohoInvoiceRequestDataType::hasValue(element)) {
                        return True;
                    }
                }
                return False;
        }
        return True;
    }
}

#! A line item of an invoice that is created
/** Other fields of the API are accepted and sent without a check

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceInvoiceLineItemRequestDataType inherits ZohoInvoiceRequestDataType {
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
                "type": SoftFloatType,
                "required": True,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatType,
                "required": True,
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
                "type": new ZohoInvoiceDiscountDataType(),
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
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceInvoiceLineItemRequest", Fields) {
    }
}

#! A line item of an invoice that is updated; the quantity is optional
/** Other fields of the API are accepted and sent without a check

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdateInvoiceLineItemRequestDataType inherits ZohoInvoiceRequestDataType {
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
                "type": SoftFloatType,
                "required": True,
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
                "type": new ZohoInvoiceDiscountDataType(),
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
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdateInvoiceLineItemRequest", Fields) {
    }
}

#! A line item of an estimate
/** Other fields of the API are accepted and sent without a check

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceEstimateLineItemRequestDataType inherits ZohoInvoiceRequestDataType {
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
                "type": SoftFloatType,
                "required": True,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatType,
                "required": True,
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
                "type": new ZohoInvoiceDiscountDataType(),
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
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceEstimateLineItemRequest", Fields) {
    }
}

#! A line item of a recurring invoice
/** Other fields of the API are accepted and sent without a check

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceRecurringInvoiceLineItemRequestDataType inherits ZohoInvoiceRequestDataType {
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
                "type": SoftIntOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price per unit",
                "desc": "The price per unit for this item",
                "type": SoftFloatOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount applied to this line item",
                "type": new ZohoInvoiceDiscountDataType(True),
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
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceRecurringInvoiceLineItemRequest", Fields) {
    }
}

#! A contact person of a contact
/** Other fields of the API are accepted and sent without a check

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceContactPersonRequestDataType inherits ZohoInvoiceRequestDataType {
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
                "desc": "Email address of the contact person",
                "type": SoftStringOrNothingType,
            },
            "phone": {
                "display_name": "Phone",
                "short_desc": "Phone number",
                "desc": "Phone number of the contact person",
                "type": SoftStringOrNothingType,
            },
            "mobile": {
                "display_name": "Mobile",
                "short_desc": "Mobile phone number",
                "desc": "Mobile phone number of the contact person",
                "type": SoftStringOrNothingType,
            },
            "is_primary_contact": {
                "display_name": "Primary contact",
                "short_desc": "Primary contact person",
                "desc": "Mark as the primary contact person",
                "type": SoftBoolOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceContactPersonRequest", Fields) {
    }
}

#! The address of a contact
/** Other fields of the API are accepted and sent without a check

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceAddressRequestDataType inherits ZohoInvoiceRequestDataType {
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
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceAddressRequest", Fields) {
    }
}

#! An invoice that a payment is for
/** Other fields of the API are accepted and sent without a check

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoicePaymentInvoiceRequestDataType inherits ZohoInvoiceRequestDataType {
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
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoicePaymentInvoiceRequest", Fields) {
    }
}

#! The value of a custom field
/** Other fields of the API are accepted and sent without a check

    @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCustomFieldRequestDataType inherits ZohoInvoiceRequestDataType {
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
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCustomFieldRequest", Fields) {
    }
}

#! The request type for creating an invoice
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCreateInvoiceRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for the invoice",
                "desc": "The ID of the customer for this invoice",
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
                "type": new SoftListDataType(new ZohoInvoiceInvoiceLineItemRequestDataType(), False),
                "required": True,
            },
            "date": {
                "display_name": "Invoice date",
                "short_desc": "Date of the invoice",
                "desc": "The date of the invoice (`YYYY-MM-DD` format)",
                "type": new ZohoInvoiceDateDataType(),
                "required": True,
            },
            "due_date": {
                "display_name": "Due date",
                "short_desc": "Payment due date",
                "desc": "The date payment is due (`YYYY-MM-DD` format)",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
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
                "type": new ZohoInvoiceDiscountDataType(),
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
            "project_id": {
                "display_name": "Project",
                "short_desc": "Associated project",
                "desc": "Associated project",
                "type": SoftStringOrNothingType,
                "ref_data": "projects",
                "depends_on": ("organization_id",),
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
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCreateInvoiceRequest", Fields, True) {
    }
}

#! The request type for updating an invoice
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdateInvoiceRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "invoice_id": {
                "display_name": "Invoice ID",
                "short_desc": "The invoice to update",
                "desc": "The ID of the invoice to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "invoices",
                "depends_on": ("organization_id",),
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for the invoice",
                "desc": "The ID of the customer for this invoice",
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
                "type": new SoftListDataType(new ZohoInvoiceUpdateInvoiceLineItemRequestDataType(), False),
                "required": True,
            },
            "date": {
                "display_name": "Invoice date",
                "short_desc": "Date of the invoice",
                "desc": "The date of the invoice (`YYYY-MM-DD` format)",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
            },
            "due_date": {
                "display_name": "Due date",
                "short_desc": "Payment due date",
                "desc": "The date payment is due (`YYYY-MM-DD` format)",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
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
                "type": new ZohoInvoiceDiscountDataType(),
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
            "project_id": {
                "display_name": "Project",
                "short_desc": "Associated project",
                "desc": "Associated project",
                "type": SoftStringOrNothingType,
                "ref_data": "projects",
                "depends_on": ("organization_id",),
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
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdateInvoiceRequest", Fields, True) {
    }
}

#! The request type for creating a recurring invoice
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCreateRecurringInvoiceRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for the recurring invoice",
                "desc": "The customer for the recurring invoice",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "recurrence_name": {
                "display_name": "Profile name",
                "short_desc": "Name of the recurring invoice",
                "desc": "Name of the recurring invoice",
                "type": SoftStringType,
                "required": True,
            },
            "recurrence_frequency": {
                "display_name": "Frequency",
                "short_desc": "Recurrence pattern",
                "desc": "Recurrence pattern",
                "type": SoftStringType,
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "days", "desc": "Days"},
                    <AllowedValueInfo>{"value": "weeks", "desc": "Weeks"},
                    <AllowedValueInfo>{"value": "months", "desc": "Months"},
                    <AllowedValueInfo>{"value": "years", "desc": "Years"},
                ),
            },
            "repeat_every": {
                "display_name": "Interval count",
                "short_desc": "Interval count",
                "desc": "Integer used with the unit e.g. 1 (every 1 week), 2 (every 2 months)",
                "type": SoftIntOrNothingType,
            },
            "start_date": {
                "display_name": "Start date",
                "short_desc": "Start date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
            },
            "end_date": {
                "display_name": "End date",
                "short_desc": "End date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Invoice line items",
                "desc": "The line items on the invoice. Other fields of the API can be given here, too; they are "
                    "sent without a check.",
                "type": new SoftListDataType(new ZohoInvoiceRecurringInvoiceLineItemRequestDataType(), True),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "PO number or external reference",
                "desc": "External reference such as purchase order number or contract number",
                "type": SoftStringOrNothingType,
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCreateRecurringInvoiceRequest", Fields, True) {
    }
}

#! The request type for updating a recurring invoice
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdateRecurringInvoiceRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "recurring_invoice_id": {
                "display_name": "Recurring invoice ID",
                "short_desc": "The recurring invoice to update",
                "desc": "The recurring invoice to update",
                "type": SoftStringType,
                "required": True,
            },
        } + ZohoInvoiceCreateRecurringInvoiceRequestDataType::Fields;
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdateRecurringInvoiceRequest", Fields, True) {
    }
}

#! The request type for creating a contact
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCreateContactRequestDataType inherits ZohoInvoiceRequestDataType {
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
            "company_name": {
                "display_name": "Company name",
                "short_desc": "Company or organization name",
                "desc": "The name of the contact's company or organization",
                "type": SoftStringOrNothingType,
            },
            "contact_persons": {
                "display_name": "Contact persons",
                "short_desc": "List of contact persons",
                "desc": "List of contact persons. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceContactPersonRequestDataType(), True),
            },
            "website": {
                "display_name": "Website",
                "short_desc": "Website URL",
                "desc": "Website URL for the contact or company",
                "type": SoftStringOrNothingType,
            },
            "billing_address": {
                "display_name": "Billing address",
                "short_desc": "Billing address",
                "desc": "Billing address. Other fields of the API can be given here, too; they are sent without a "
                    "check.",
                "type": new ZohoInvoiceAddressRequestDataType().getOrNothingType(),
            },
            "payment_terms": {
                "display_name": "Payment terms",
                "short_desc": "Default payment terms",
                "desc": "Default payment terms in days for this contact",
                "type": SoftIntOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Internal notes",
                "desc": "Internal notes about this contact (not visible to customer)",
                "type": SoftStringOrNothingType,
            },
            "currency_id": {
                "display_name": "Currency",
                "short_desc": "Currency for transactions",
                "desc": "Currency ID for transactions with this contact",
                "type": SoftStringOrNothingType,
                "ref_data": "currencies",
                "depends_on": ("organization_id",),
            },
            "shipping_address": {
                "display_name": "Shipping address",
                "short_desc": "Shipping address details",
                "desc": "Shipping address details. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new ZohoInvoiceAddressRequestDataType().getOrNothingType(),
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCreateContactRequest", Fields, True) {
    }
}

#! The request type for updating a contact
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdateContactRequestDataType inherits ZohoInvoiceRequestDataType {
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
        } + ZohoInvoiceCreateContactRequestDataType::Fields;
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdateContactRequest", Fields, True) {
    }
}

#! The request type for creating an expense
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCreateExpenseRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "account_id": {
                "display_name": "Account",
                "short_desc": "Expense account",
                "desc": "Expense account",
                "type": SoftStringOrNothingType,
            },
            "amount": {
                "display_name": "Amount",
                "short_desc": "Expense amount",
                "desc": "Expense amount",
                "type": SoftFloatType,
                "required": True,
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Receipt or reference number",
                "desc": "Receipt number or other reference",
                "type": SoftStringType,
                "required": True,
            },
            "date": {
                "display_name": "Expense date",
                "short_desc": "Date of the expense",
                "desc": "Expense date in YYYY-MM-DD format",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Expense description",
                "desc": "Description of the expense",
                "type": SoftStringOrNothingType,
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "Customer for billable expense",
                "desc": "Customer to bill this expense to (for billable expenses)",
                "type": SoftStringOrNothingType,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "project_id": {
                "display_name": "Project",
                "short_desc": "Associated project",
                "desc": "Project to associate this expense with",
                "type": SoftStringOrNothingType,
                "ref_data": "projects",
                "depends_on": ("organization_id",),
            },
            "tax_id": {
                "display_name": "Tax",
                "short_desc": "Tax rate to apply",
                "desc": "Tax rate ID to apply to this expense",
                "type": SoftStringOrNothingType,
                "ref_data": "taxes",
                "depends_on": ("organization_id",),
            },
            "is_billable": {
                "display_name": "Billable",
                "short_desc": "Is this expense billable?",
                "desc": "Whether this expense should be billed to a customer",
                "type": SoftBoolOrNothingType,
            },
            "currency_id": {
                "display_name": "Currency",
                "short_desc": "Currency ID",
                "desc": "Currency ID",
                "type": SoftStringOrNothingType,
                "ref_data": "currencies",
                "depends_on": ("organization_id",),
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCreateExpenseRequest", Fields, True) {
    }
}

#! The request type for updating an expense
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdateExpenseRequestDataType inherits ZohoInvoiceRequestDataType {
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
        } + ZohoInvoiceCreateExpenseRequestDataType::Fields;
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdateExpenseRequest", Fields, True) {
    }
}

#! The request type for creating a recurring expense
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCreateRecurringExpenseRequestDataType inherits ZohoInvoiceRequestDataType {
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
            "recurrence_name": {
                "display_name": "Profile name",
                "short_desc": "Name of the recurring expense",
                "desc": "Name of the recurring expense",
                "type": SoftStringType,
                "required": True,
            },
            "start_date": {
                "display_name": "Start date",
                "short_desc": "Start date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInvoiceDateDataType(),
                "required": True,
            },
            "recurrence_frequency": {
                "display_name": "Frequency",
                "short_desc": "Recurrence pattern",
                "desc": "Recurrence pattern",
                "type": SoftStringType,
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "days", "desc": "Days"},
                    <AllowedValueInfo>{"value": "weeks", "desc": "Weeks"},
                    <AllowedValueInfo>{"value": "months", "desc": "Months"},
                    <AllowedValueInfo>{"value": "years", "desc": "Years"},
                ),
            },
            "repeat_every": {
                "display_name": "Interval count",
                "short_desc": "Interval count",
                "desc": "Integer used with the unit e.g. 1 (every 1 week), 2 (every 2 months)",
                "type": SoftStringType,
                "required": True,
            },
            "amount": {
                "display_name": "Amount",
                "short_desc": "Expense amount",
                "desc": "Expense amount",
                "type": SoftFloatType,
                "required": True,
            },
            "end_date": {
                "display_name": "End date",
                "short_desc": "End date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "Customer for billable expense",
                "desc": "Customer to bill this expense to (for billable expenses)",
                "type": SoftStringOrNothingType,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "project_id": {
                "display_name": "Project",
                "short_desc": "Associated project",
                "desc": "Project to associate this expense with",
                "type": SoftStringOrNothingType,
                "ref_data": "projects",
                "depends_on": ("organization_id",),
            },
            "tax_id": {
                "display_name": "Tax",
                "short_desc": "Tax rate to apply",
                "desc": "Tax rate ID to apply to this expense",
                "type": SoftStringOrNothingType,
                "ref_data": "taxes",
                "depends_on": ("organization_id",),
            },
            "is_billable": {
                "display_name": "Billable",
                "short_desc": "Is this expense billable?",
                "desc": "Whether this expense should be billed to a customer",
                "type": SoftBoolOrNothingType,
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCreateRecurringExpenseRequest", Fields, True) {
    }
}

#! The request type for updating a recurring expense
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdateRecurringExpenseRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "recurring_expense_id": {
                "display_name": "Recurring expense ID",
                "short_desc": "The recurring expense to update",
                "desc": "The recurring expense to update",
                "type": SoftStringType,
                "required": True,
            },
        } + ZohoInvoiceCreateRecurringExpenseRequestDataType::Fields;
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdateRecurringExpenseRequest", Fields, True) {
    }
}

#! The request type for creating a payment
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCreatePaymentRequestDataType inherits ZohoInvoiceRequestDataType {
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
                "short_desc": "Payment method",
                "desc": "How the payment was received",
                "type": SoftStringType,
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "cash", "desc": "Cash payment"},
                    <AllowedValueInfo>{"value": "check", "desc": "Check"},
                    <AllowedValueInfo>{"value": "creditcard", "desc": "Credit card"},
                    <AllowedValueInfo>{"value": "banktransfer", "desc": "Bank transfer"},
                    <AllowedValueInfo>{"value": "paypal", "desc": "PayPal"},
                    <AllowedValueInfo>{"value": "other", "desc": "Other payment method"},
                ),
            },
            "amount": {
                "display_name": "Amount",
                "short_desc": "Payment amount",
                "desc": "The amount of the payment",
                "type": SoftFloatType,
                "required": True,
            },
            "date": {
                "display_name": "Payment date",
                "short_desc": "Date of payment",
                "desc": "Payment date in YYYY-MM-DD format",
                "type": new ZohoInvoiceDateDataType(),
                "required": True,
            },
            "invoices": {
                "display_name": "Invoices",
                "short_desc": "Invoices to apply payment to",
                "desc": "List of invoices with fields: `invoice_id`, `amount_applied`. Other fields of the API can "
                    "be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInvoicePaymentInvoiceRequestDataType(), False),
                "required": True,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Payment description",
                "desc": "Description or notes about this payment",
                "type": SoftStringOrNothingType,
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Check number or reference",
                "desc": "Check number, transaction ID, or other reference",
                "type": SoftStringOrNothingType,
            },
            "bank_charges": {
                "display_name": "Bank charges",
                "short_desc": "Bank fees incurred",
                "desc": "Bank charges or fees deducted from the payment",
                "type": SoftFloatOrNothingType,
            },
            "exchange_rate": {
                "display_name": "Exchange rate",
                "short_desc": "Currency exchange rate",
                "desc": "Exchange rate if payment is in different currency",
                "type": SoftFloatOrNothingType,
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCreatePaymentRequest", Fields, True) {
    }
}

#! The request type for updating a payment
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdatePaymentRequestDataType inherits ZohoInvoiceRequestDataType {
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
        } + ZohoInvoiceCreatePaymentRequestDataType::Fields;
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdatePaymentRequest", Fields, True) {
    }
}

#! The request type for creating an estimate
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCreateEstimateRequestDataType inherits ZohoInvoiceRequestDataType {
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
                "desc": "Estimate line items. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceEstimateLineItemRequestDataType(), False),
                "required": True,
            },
            "date": {
                "display_name": "Estimate date",
                "short_desc": "Date of the estimate",
                "desc": "Estimate date in YYYY-MM-DD format",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
            },
            "expiry_date": {
                "display_name": "Expiry date",
                "short_desc": "When the estimate expires",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "PO number or external reference",
                "desc": "External reference such as purchase order number or contract number",
                "type": SoftStringOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage to apply to the estimate",
                "type": new ZohoInvoiceDiscountDataType(),
            },
            "discount_type": {
                "display_name": "Discount type",
                "short_desc": "How discount is applied",
                "desc": "Whether discount is applied at entity level or item level",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "entity_level", "desc": "Apply discount to entire estimate total"},
                    <AllowedValueInfo>{"value": "item_level", "desc": "Apply discount at line item level"},
                ),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Customer-visible notes",
                "desc": "Notes that will be visible to the customer on the estimate",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms & conditions",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions for this estimate",
                "type": SoftStringOrNothingType,
            },
            "salesperson_name": {
                "display_name": "Salesperson",
                "short_desc": "Salesperson name",
                "desc": "Name of the salesperson for this estimate",
                "type": SoftStringOrNothingType,
            },
            "template_id": {
                "display_name": "Template",
                "short_desc": "PDF template to use",
                "desc": "ID of the PDF template to use for this estimate",
                "type": SoftStringOrNothingType,
            },
            "estimate_number": {
                "display_name": "Estimate number",
                "short_desc": "Estimate number",
                "desc": "Estimate number",
                "type": SoftStringOrNothingType,
            },
            "project_id": {
                "display_name": "Project",
                "short_desc": "Associated project",
                "desc": "Associated project",
                "type": SoftStringOrNothingType,
                "ref_data": "projects",
                "depends_on": ("organization_id",),
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCreateEstimateRequest", Fields, True) {
    }
}

#! The request type for updating an estimate
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdateEstimateRequestDataType inherits ZohoInvoiceRequestDataType {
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
                "desc": "Estimate line items. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceEstimateLineItemRequestDataType(), True),
            },
            "date": {
                "display_name": "Estimate date",
                "short_desc": "Date of the estimate",
                "desc": "Estimate date in YYYY-MM-DD format",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
            },
            "expiry_date": {
                "display_name": "Expiry date",
                "short_desc": "When the estimate expires",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInvoiceDateDataType(StringOrNothingType),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "PO number or external reference",
                "desc": "External reference such as purchase order number or contract number",
                "type": SoftStringOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage to apply to the estimate",
                "type": new ZohoInvoiceDiscountDataType(),
            },
            "discount_type": {
                "display_name": "Discount type",
                "short_desc": "How discount is applied",
                "desc": "Whether discount is applied at entity level or item level",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "entity_level", "desc": "Apply discount to entire estimate total"},
                    <AllowedValueInfo>{"value": "item_level", "desc": "Apply discount at line item level"},
                ),
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Customer-visible notes",
                "desc": "Notes that will be visible to the customer on the estimate",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms & conditions",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions for this estimate",
                "type": SoftStringOrNothingType,
            },
            "salesperson_name": {
                "display_name": "Salesperson",
                "short_desc": "Salesperson name",
                "desc": "Name of the salesperson for this estimate",
                "type": SoftStringOrNothingType,
            },
            "template_id": {
                "display_name": "Template",
                "short_desc": "PDF template to use",
                "desc": "ID of the PDF template to use for this estimate",
                "type": SoftStringOrNothingType,
            },
            "estimate_number": {
                "display_name": "Estimate number",
                "short_desc": "Estimate number",
                "desc": "Estimate number",
                "type": SoftStringOrNothingType,
            },
            "project_id": {
                "display_name": "Project",
                "short_desc": "Associated project",
                "desc": "Associated project",
                "type": SoftStringOrNothingType,
                "ref_data": "projects",
                "depends_on": ("organization_id",),
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdateEstimateRequest", Fields, True) {
    }
}

#! The request type for creating a project
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCreateProjectRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "project_name": {
                "display_name": "Project name",
                "short_desc": "Name of the project",
                "desc": "The name of the project",
                "type": SoftStringType,
                "required": True,
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for the project",
                "desc": "The customer for the project",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "billing_type": {
                "display_name": "Billing type",
                "short_desc": "How project is billed",
                "desc": "The billing method for this project",
                "type": SoftStringType,
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "fixed_cost_for_project", "desc": "Fixed cost for entire project"},
                    <AllowedValueInfo>{"value": "based_on_project_hours", "desc": "Based on total project hours"},
                    <AllowedValueInfo>{"value": "based_on_staff_hours", "desc": "Based on staff hours"},
                    <AllowedValueInfo>{"value": "based_on_task_hours", "desc": "Based on task hours"},
                ),
            },
            "user_id": {
                "display_name": "User ID",
                "short_desc": "The user to add to the project",
                "desc": "The user to add to the project",
                "type": SoftStringType,
                "required": True,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Project description",
                "desc": "Detailed description of the project",
                "type": SoftStringOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Hourly rate or fixed cost",
                "desc": "Hourly billing rate or fixed project cost (depending on billing type)",
                "type": new ZohoInvoiceNumberTextDataType(),
            },
            "budget_type": {
                "display_name": "Budget type",
                "short_desc": "How budget is tracked",
                "desc": "The type of budget tracking for this project",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "total_project_cost", "desc": "Total project cost budget"},
                    <AllowedValueInfo>{"value": "total_project_hours", "desc": "Total project hours budget"},
                    <AllowedValueInfo>{"value": "hours_per_task", "desc": "Hours per task budget"},
                    <AllowedValueInfo>{"value": "hours_per_staff", "desc": "Hours per staff budget"},
                ),
            },
            "budget_hours": {
                "display_name": "Budget hours",
                "short_desc": "Budget hours",
                "desc": "Budget hours",
                "type": new ZohoInvoiceNumberTextDataType(),
            },
            "budget_amount": {
                "display_name": "Budget amount",
                "short_desc": "Budget amount",
                "desc": "Budget amount",
                "type": new ZohoInvoiceNumberTextDataType(),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCreateProjectRequest", Fields, True) {
    }
}

#! The request type for updating a project
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdateProjectRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "project_id": {
                "display_name": "Project ID",
                "short_desc": "The project to update",
                "desc": "The project to update",
                "type": SoftStringType,
                "required": True,
            },
        } + ZohoInvoiceCreateProjectRequestDataType::Fields;
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdateProjectRequest", Fields, True) {
    }
}

#! The request type for creating an item
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceCreateItemRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "name": {
                "display_name": "Item name",
                "short_desc": "Name of the item",
                "desc": "The name of the item",
                "type": SoftStringType,
                "required": True,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Price/rate of the item",
                "desc": "The price per unit of this item",
                "type": SoftFloatType,
                "required": True,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Item description",
                "desc": "Detailed description of the item",
                "type": SoftStringOrNothingType,
            },
            "sku": {
                "display_name": "SKU",
                "short_desc": "Stock keeping unit",
                "desc": "Stock keeping unit code for inventory tracking",
                "type": SoftStringOrNothingType,
            },
            "tax_id": {
                "display_name": "Tax",
                "short_desc": "Default tax rate",
                "desc": "Default tax rate to apply to this item",
                "type": SoftStringOrNothingType,
                "ref_data": "taxes",
                "depends_on": ("organization_id",),
            },
            "product_type": {
                "display_name": "Product type",
                "short_desc": "Type of item",
                "desc": "Whether this is a physical good or a service",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "goods", "desc": "Physical goods or products"},
                    <AllowedValueInfo>{"value": "service", "desc": "Services"},
                ),
            },
            "custom_fields": {
                "display_name": "Custom fields",
                "short_desc": "Custom field values",
                "desc": "Custom field values. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInvoiceCustomFieldRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceCreateItemRequest", Fields, True) {
    }
}

#! The request type for updating an item
/** @since ZohoInvoiceDataProvider 1.6
*/
public class ZohoInvoiceUpdateItemRequestDataType inherits ZohoInvoiceRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "item_id": {
                "display_name": "Item ID",
                "short_desc": "The item to update",
                "desc": "The item to update",
                "type": SoftStringType,
                "required": True,
            },
        } + ZohoInvoiceCreateItemRequestDataType::Fields;
    }

    #! Creates the type
    constructor() : ZohoInvoiceRequestDataType("ZohoInvoiceUpdateItemRequest", Fields, True) {
    }
}
}
