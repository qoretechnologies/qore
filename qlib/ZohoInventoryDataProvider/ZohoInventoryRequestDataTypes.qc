# -*- mode: qore; indent-tabs-mode: nil -*-
#! Zoho Inventory types of the requests that create or update a record

/*  ZohoInventoryRequestDataTypes.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ZohoInventoryDataProvider module
public namespace ZohoInventoryDataProvider {

#! The type of a date in a request: the API takes the text \c "YYYY-MM-DD"
/** Takes a date value or a text with a date; a value with a time and a time zone gives the date in that time zone

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryDateDataType inherits QoreStringDataTypeBase {
    private {
        #! If an empty text is a value: it removes the date of the record
        bool clearable;
    }

    #! Creates the type
    /** @param base_type the base type: \c StringType, or \c StringOrNothingType if the date is optional
        @param clearable \c True for a date of an update that can be removed: a text without a date is sent as an empty
        text
    */
    constructor(Type base_type = StringType, bool clearable = False) : QoreStringDataTypeBase(base_type) {
        self.clearable = clearable;
    }

    #! Returns @ref True if an empty text removes the date
    bool isClearable() {
        return clearable;
    }

    #! Returns the date as the text \c "YYYY-MM-DD"
    /** @param value the date

        @return the date as text, an empty text for a text without a date if the date can be removed, or @ref nothing if
        there is none and the date is optional

        @throw TYPE-VALUE-ERROR the value is not a calendar date from 2000 to 2100
    */
    auto acceptsValue(auto value) {
        if (value.typeCode() == NT_STRING) {
            trim value;
            if (value == "" && clearable) {
                return "";
            }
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

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryDiscountDataType inherits QoreStringDataTypeBase {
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
    become the number 0, and a required field without a value is refused

    A type that is made with the argument \c update sends an empty text, an empty list, and an address with empty texts,
    too, so that they can replace what the record has, and an empty text for a date that can be removed.  It leaves
    out a field that is not given or that is @ref null, a line without a value and a list without another line, and an
    empty number, discount, or value of a list of allowed values.  The updates that could send their requests in
    version 1.5 have such types; those of a contact person, a package, and a shipment order do not

    A request refuses a field that its type does not have.  A part of a request, such as a line item, an address, a
    contact person, or a custom field, accepts other fields of the API and sends them without a check; the fields that
    the type of the part has are checked

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryRequestDataType inherits HashDataType {
    private {
        #! If an empty text, list, and address are sent
        bool update;
    }

    #! Creates the type
    /** @param name the name of the type
        @param fields the definitions of the fields
        @param organization \c True for a request, which has the organization, too, and refuses other fields; \c False
        for a part of a request, such as a line item, which accepts other fields of the API and sends them without a
        check
        @param update \c True for a request, or for a part of one, that sends a text, a list, and an address that are
        empty
    */
    constructor(string name, hash<auto> fields, bool organization = False, bool update = False)
            : HashDataType(name) {
        self.update = update;
        if (organization) {
            fields = ZohoInventoryDataProviderBase::OrganizationIdField + fields;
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
                if (!hasValue(i.value) && !(update && isEmptyValueSent(i.key, i.value))) {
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

    #! Returns @ref True if a type made with \c update sends this empty value
    /** @param name the name of the field
        @param value a value for which @ref hasValue() returns @ref False

        @return @ref True if the value is given and the field is a text, a date that can be removed, a list, or an
        address, or if the type does not have the field; the ID of the record is required, so it is no such text
    */
    private bool isEmptyValueSent(string name, auto value) {
        if (!exists value || value === NULL) {
            return False;
        }
        *AbstractDataField field = getFields(){name};
        if (!field) {
            return True;
        }
        AbstractDataProviderType type = field.getType();
        switch (value.typeCode()) {
            case NT_STRING:
                if (type instanceof ZohoInventoryDateDataType) {
                    return cast<ZohoInventoryDateDataType>(type).isClearable();
                }
                return type.getBaseTypeCode() == NT_STRING && !field.isMandatory() && !field.getAllowedValues()
                    && !(type instanceof ZohoInventoryDiscountDataType);
            case NT_LIST:
                # a list with nothing but empty lines is no empty list, which could remove all lines of the record
                return type.getBaseTypeCode() == NT_LIST && !value;
            case NT_HASH:
                return type.getBaseTypeCode() == NT_HASH
                    && (!value || (select value.values(), exists $1 && $1 !== NULL));
        }
        return False;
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
                    if (ZohoInventoryRequestDataType::hasValue(element)) {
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

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryInvoiceLineItemRequestDataType inherits ZohoInventoryRequestDataType {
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
                "type": new ZohoInventoryDiscountDataType(),
            },
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
            "salesorder_item_id": {
                "display_name": "Sales order item ID",
                "short_desc": "The line item of the sales order",
                "desc": "The ID of the line item of the sales order that the invoice is for",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryInvoiceLineItemRequest", Fields) {
    }
}

#! A line item of a package that is created
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryPackageLineItemRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "so_line_item_id": {
                "display_name": "Sales order item ID",
                "short_desc": "The line item of the sales order",
                "desc": "The ID of the line item of the sales order",
                "type": SoftStringOrNothingType,
            },
            "quantity": {
                "display_name": "Quantity",
                "short_desc": "Quantity of items",
                "desc": "The quantity of items",
                "type": SoftFloatOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryPackageLineItemRequest", Fields) {
    }
}

#! A line item of a package that is updated
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdatePackageLineItemRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "line_item_id": {
                "display_name": "Line item ID",
                "short_desc": "ID of an existing line item to update",
                "desc": "ID of an existing line item to update",
                "type": SoftStringOrNothingType,
            },
            "so_line_item_id": {
                "display_name": "Sales order item ID",
                "short_desc": "The line item of the sales order",
                "desc": "The ID of the line item of the sales order",
                "type": SoftStringOrNothingType,
            },
            "quantity": {
                "display_name": "Quantity",
                "short_desc": "Quantity of items",
                "desc": "The quantity of items",
                "type": SoftFloatOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdatePackageLineItemRequest", Fields) {
    }
}

#! The request type for creating a shipment order
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreateShipmentOrderRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "shipment_number": {
                "display_name": "Shipment number",
                "short_desc": "Shipment order number",
                "desc": "Shipment order number",
                "type": SoftStringType,
                "required": True,
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Shipment date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(),
                "required": True,
            },
            "delivery_method": {
                "display_name": "Delivery method",
                "short_desc": "Method of delivery",
                "desc": "Method of delivery",
                "type": SoftStringType,
                "required": True,
            },
            "salesorder_id": {
                "display_name": "Sales order",
                "short_desc": "The sales order for this shipment",
                "desc": "The sales order for this shipment",
                "type": SoftStringType,
                "required": True,
                "ref_data": "salesorders",
                "depends_on": ("organization_id",),
            },
            "package_ids": {
                "display_name": "Package IDs",
                "short_desc": "Packages to include in shipment",
                "desc": "List of package IDs to include",
                "type": new SoftListDataType(SoftStringType),
                "required": True,
                "ref_data": "packages",
                "depends_on": ("organization_id",),
            },
            "tracking_number": {
                "display_name": "Tracking number",
                "short_desc": "Shipment tracking number",
                "desc": "Shipment tracking number",
                "type": SoftStringType,
                "required": True,
            },
            "shipping_charge": {
                "display_name": "Shipping charge",
                "short_desc": "Shipping charge amount",
                "desc": "Shipping charge amount",
                "type": SoftFloatOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Shipment notes",
                "desc": "Shipment notes",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreateShipmentOrderRequest", Fields, True) {
    }
}

#! The request type for updating a shipment order
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateShipmentOrderRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "shipment_id": {
                "display_name": "Shipment order",
                "short_desc": "The shipment order to update",
                "desc": "The shipment order to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "shipmentorders",
                "depends_on": ("organization_id",),
            },
            "shipment_number": {
                "display_name": "Shipment number",
                "short_desc": "Shipment order number",
                "desc": "Shipment order number",
                "type": SoftStringOrNothingType,
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Shipment date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType),
            },
            "delivery_method": {
                "display_name": "Delivery method",
                "short_desc": "Method of delivery",
                "desc": "Method of delivery",
                "type": SoftStringOrNothingType,
            },
            "salesorder_id": {
                "display_name": "Sales order",
                "short_desc": "The sales order for this shipment",
                "desc": "The sales order for this shipment",
                "type": SoftStringOrNothingType,
                "ref_data": "salesorders",
                "depends_on": ("organization_id",),
            },
            "package_ids": {
                "display_name": "Package IDs",
                "short_desc": "Packages to include in shipment",
                "desc": "List of package IDs to include",
                "type": new SoftListDataType(SoftStringType, True),
                "ref_data": "packages",
                "depends_on": ("organization_id",),
            },
            "tracking_number": {
                "display_name": "Tracking number",
                "short_desc": "Shipment tracking number",
                "desc": "Shipment tracking number",
                "type": SoftStringOrNothingType,
            },
            "shipping_charge": {
                "display_name": "Shipping charge",
                "short_desc": "Shipping charge amount",
                "desc": "Shipping charge amount",
                "type": SoftFloatOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Shipment notes",
                "desc": "Shipment notes",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateShipmentOrderRequest", Fields, True) {
    }
}

#! The request type for creating a package
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreatePackageRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "salesorder_id": {
                "display_name": "Sales order",
                "short_desc": "The sales order for this package",
                "desc": "The sales order for this package",
                "type": SoftStringType,
                "required": True,
                "ref_data": "salesorders",
                "depends_on": ("organization_id",),
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Package date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(),
                "required": True,
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Package line items",
                "desc": "List of items with so_line_item_id and quantity. Other fields of the API can be given "
                    "here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryPackageLineItemRequestDataType(), False),
                "required": True,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Package notes",
                "desc": "Package notes",
                "type": SoftStringOrNothingType,
            },
            "package_number": {
                "display_name": "Package number",
                "short_desc": "Custom package number",
                "desc": "Custom package number",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreatePackageRequest", Fields, True) {
    }
}

#! The request type for updating a package
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdatePackageRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "package_id": {
                "display_name": "Package",
                "short_desc": "The package to update",
                "desc": "The package to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "packages",
                "depends_on": ("organization_id",),
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Package date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(),
                "required": True,
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Package line items",
                "desc": "List of items with so_line_item_id and quantity. Other fields of the API can be given "
                    "here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryUpdatePackageLineItemRequestDataType(), False),
                "required": True,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Package notes",
                "desc": "Package notes",
                "type": SoftStringOrNothingType,
            },
            "package_number": {
                "display_name": "Package number",
                "short_desc": "Custom package number",
                "desc": "Custom package number",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdatePackageRequest", Fields, True) {
    }
}

#! The request type for updating a contact person
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateContactPersonRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "contact_person_id": {
                "display_name": "Contact person",
                "short_desc": "The contact person to update",
                "desc": "The contact person to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "contact_persons",
                "depends_on": ("organization_id",),
            },
            "contact_id": {
                "display_name": "Contact",
                "short_desc": "The parent contact",
                "desc": "The parent contact",
                "type": SoftStringType,
                "required": True,
                "ref_data": "contacts",
                "depends_on": ("organization_id",),
            },
            "first_name": {
                "display_name": "First name",
                "short_desc": "First name of the contact person",
                "desc": "First name of the contact person",
                "type": SoftStringType,
                "required": True,
            },
            "last_name": {
                "display_name": "Last name",
                "short_desc": "Last name of the contact person",
                "desc": "Last name of the contact person",
                "type": SoftStringOrNothingType,
            },
            "salutation": {
                "display_name": "Salutation",
                "short_desc": "Salutation",
                "desc": "Salutation",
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
                "short_desc": "Job title or designation",
                "desc": "Job title or designation",
                "type": SoftStringOrNothingType,
            },
            "department": {
                "display_name": "Department",
                "short_desc": "Department",
                "desc": "Department",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateContactPersonRequest", Fields, True) {
    }
}

#! The request type for creating an item
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreateItemRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "name": {
                "display_name": "Name",
                "short_desc": "Item name",
                "desc": "Item name",
                "type": SoftStringType,
                "required": True,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Selling price of the item",
                "desc": "Selling price of the item",
                "type": SoftFloatOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Item description",
                "desc": "Item description",
                "type": SoftStringOrNothingType,
            },
            "sku": {
                "display_name": "SKU",
                "short_desc": "Stock keeping unit",
                "desc": "Stock keeping unit",
                "type": SoftStringOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "Unit of measurement",
                "type": SoftStringOrNothingType,
            },
            "item_type": {
                "display_name": "Item type",
                "short_desc": "Type of item",
                "desc": "The type of the item",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "inventory", "desc": "Inventory item"},
                    <AllowedValueInfo>{"value": "sales", "desc": "Sales item"},
                    <AllowedValueInfo>{"value": "purchases", "desc": "Purchase item"},
                    <AllowedValueInfo>{"value": "sales_and_purchases", "desc": "Sales and purchase item"},
                ),
            },
            "purchase_rate": {
                "display_name": "Purchase rate",
                "short_desc": "Cost price of the item",
                "desc": "Cost price of the item",
                "type": SoftFloatOrNothingType,
            },
            "purchase_description": {
                "display_name": "Purchase description",
                "short_desc": "Purchase description",
                "desc": "The purchase description of the item",
                "type": SoftStringOrNothingType,
            },
            "purchase_account_id": {
                "display_name": "Purchase account",
                "short_desc": "Purchase account",
                "desc": "Purchase account",
                "type": SoftStringOrNothingType,
            },
            "inventory_account_id": {
                "display_name": "Inventory account",
                "short_desc": "Inventory account",
                "desc": "Inventory account",
                "type": SoftStringOrNothingType,
            },
            "reorder_level": {
                "display_name": "Reorder level",
                "short_desc": "Reorder level",
                "desc": "The reorder level/point for the item",
                "type": SoftFloatOrNothingType,
            },
            "vendor_id": {
                "display_name": "Vendor",
                "short_desc": "Preferred vendor",
                "desc": "The preferred vendor for the item",
                "type": SoftStringOrNothingType,
                "ref_data": "vendors",
                "depends_on": ("organization_id",),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreateItemRequest", Fields, True) {
    }
}

#! The request type for creating an invoice
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreateInvoiceRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for this invoice",
                "desc": "The customer for this invoice",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Invoice line items",
                "desc": "List of line items with item_id, rate, quantity, etc. Other fields of the API can be "
                    "given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryInvoiceLineItemRequestDataType(), False),
                "required": True,
            },
            "invoice_number": {
                "display_name": "Invoice number",
                "short_desc": "Custom invoice number",
                "desc": "Custom invoice number",
                "type": SoftStringOrNothingType,
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Invoice date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType),
            },
            "due_date": {
                "display_name": "Due date",
                "short_desc": "Payment due date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType),
            },
            "payment_terms": {
                "display_name": "Payment terms",
                "short_desc": "Payment terms in days",
                "desc": "Payment terms in days",
                "type": SoftIntOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage",
                "type": new ZohoInventoryDiscountDataType(),
            },
            "shipping_charge": {
                "display_name": "Shipping charge",
                "short_desc": "Shipping charge",
                "desc": "The shipping charge on the invoice",
                "type": SoftFloatOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Invoice notes",
                "desc": "Invoice notes",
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
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreateInvoiceRequest", Fields, True) {
    }
}

#! A contact person of a contact
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryContactPersonRequestDataType inherits ZohoInventoryRequestDataType {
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
                "short_desc": "First name",
                "desc": "First name of the contact person",
                "type": SoftStringOrNothingType,
            },
            "last_name": {
                "display_name": "Last name",
                "short_desc": "Last name",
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
                "short_desc": "Mark as the primary contact person",
                "desc": "Mark as the primary contact person",
                "type": SoftBoolOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryContactPersonRequest", Fields) {
    }
}

#! An address of a contact
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryAddressRequestDataType inherits ZohoInventoryRequestDataType {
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
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryAddressRequest", Fields) {
    }
}

#! An address of a contact that is updated
/** It has the fields of the address of a new contact; an empty text is sent, too.  Other fields of the API are accepted
    and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateAddressRequestDataType inherits ZohoInventoryRequestDataType {
    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateAddressRequest",
            ZohoInventoryAddressRequestDataType::Fields, False, True) {
    }
}

#! An item of an item group that is created
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryItemGroupItemRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "name": {
                "display_name": "Name",
                "short_desc": "Item name",
                "desc": "Item name",
                "type": SoftStringOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Selling price of the item",
                "desc": "Selling price of the item",
                "type": SoftFloatOrNothingType,
            },
            "purchase_rate": {
                "display_name": "Purchase rate",
                "short_desc": "Cost price of the item",
                "desc": "Cost price of the item",
                "type": SoftFloatOrNothingType,
            },
            "sku": {
                "display_name": "SKU",
                "short_desc": "Stock keeping unit",
                "desc": "Stock keeping unit",
                "type": SoftStringOrNothingType,
            },
            "attribute_option_name1": {
                "display_name": "Attribute option",
                "short_desc": "The option of the attribute that the item has",
                "desc": "The option of the attribute that the item has, ex: `Small`",
                "type": SoftStringOrNothingType,
            },
            "reorder_level": {
                "display_name": "Reorder level",
                "short_desc": "Reorder level",
                "desc": "The reorder level/point for the item",
                "type": SoftFloatOrNothingType,
            },
            "initial_stock": {
                "display_name": "Opening stock",
                "short_desc": "The opening stock of the item",
                "desc": "The opening stock of the item",
                "type": SoftFloatOrNothingType,
            },
            "initial_stock_rate": {
                "display_name": "Opening stock value",
                "short_desc": "The opening stock value of the item",
                "desc": "The opening stock value of the item",
                "type": SoftFloatOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryItemGroupItemRequest", Fields) {
    }
}

#! An item of an item group that is updated
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateItemGroupItemRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions
        const Fields = {
            "name": {
                "display_name": "Name",
                "short_desc": "Item name",
                "desc": "Item name",
                "type": SoftStringOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Selling price of the item",
                "desc": "Selling price of the item",
                "type": SoftFloatOrNothingType,
            },
            "purchase_rate": {
                "display_name": "Purchase rate",
                "short_desc": "Cost price of the item",
                "desc": "Cost price of the item",
                "type": SoftFloatOrNothingType,
            },
            "sku": {
                "display_name": "SKU",
                "short_desc": "Stock keeping unit",
                "desc": "Stock keeping unit",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateItemGroupItemRequest", Fields, False, True) {
    }
}

#! A line item of an inventory adjustment
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryItemAdjustmentLineItemRequestDataType inherits ZohoInventoryRequestDataType {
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
            "quantity_adjusted": {
                "display_name": "Adjusted quantity",
                "short_desc": "The adjusted quantity of the item",
                "desc": "The adjusted quantity of the item, if the adjustment type is `quantity`",
                "type": SoftFloatOrNothingType,
            },
            "item_total": {
                "display_name": "Total",
                "short_desc": "Total of the line item",
                "desc": "The total of the line item",
                "type": SoftFloatOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "The unit of measurement (e.g., pcs, hrs, kg)",
                "type": SoftStringOrNothingType,
            },
            "adjustment_account_id": {
                "display_name": "Adjustment account ID",
                "short_desc": "The account for the adjustment",
                "desc": "The ID of the account for the adjustment",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryItemAdjustmentLineItemRequest", Fields) {
    }
}

#! A line item of a purchase order that is created
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryPurchaseOrderLineItemRequestDataType inherits ZohoInventoryRequestDataType {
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
                "short_desc": "Account ID",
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
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryPurchaseOrderLineItemRequest", Fields) {
    }
}

#! A line item of a purchase order that is updated
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdatePurchaseOrderLineItemRequestDataType inherits ZohoInventoryRequestDataType {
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
                "short_desc": "Account ID",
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
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdatePurchaseOrderLineItemRequest", Fields, False,
            True) {
    }
}

#! A line item of a sales order that is created
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventorySalesOrderLineItemRequestDataType inherits ZohoInventoryRequestDataType {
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
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventorySalesOrderLineItemRequest", Fields) {
    }
}

#! A line item of a sales order that is updated
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateSalesOrderLineItemRequestDataType inherits ZohoInventoryRequestDataType {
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
            "tax_id": {
                "display_name": "Tax ID",
                "short_desc": "Tax rate ID",
                "desc": "The ID of the tax rate to apply",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateSalesOrderLineItemRequest", Fields, False, True) {
    }
}

#! A line item of an invoice that is updated
/** Other fields of the API are accepted and sent without a check

    @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateInvoiceLineItemRequestDataType inherits ZohoInventoryRequestDataType {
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
                "type": new ZohoInventoryDiscountDataType(),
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
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateInvoiceLineItemRequest", Fields, False, True) {
    }
}

#! The request type for creating a contact
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreateContactRequestDataType inherits ZohoInventoryRequestDataType {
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
                "short_desc": "Company name for the contact",
                "desc": "Company name for the contact",
                "type": SoftStringOrNothingType,
            },
            "contact_type": {
                "display_name": "Contact type",
                "short_desc": "Type of contact",
                "desc": "The type of contact",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "customer", "desc": "Customer contact"},
                    <AllowedValueInfo>{"value": "vendor", "desc": "Vendor contact"},
                ),
            },
            "payment_terms": {
                "display_name": "Payment terms",
                "short_desc": "Payment terms in days",
                "desc": "Payment terms in days",
                "type": SoftIntOrNothingType,
            },
            "currency_id": {
                "display_name": "Currency",
                "short_desc": "Currency for the contact",
                "desc": "Currency for the contact",
                "type": SoftStringOrNothingType,
                "ref_data": "currencies",
                "depends_on": ("organization_id",),
            },
            "website": {
                "display_name": "Website",
                "short_desc": "Website URL of the contact",
                "desc": "Website URL of the contact",
                "type": SoftStringOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Notes about the contact",
                "desc": "Notes about the contact",
                "type": SoftStringOrNothingType,
            },
            "contact_persons": {
                "display_name": "Contact persons",
                "short_desc": "List of contact persons",
                "desc": "List of contact persons. Other fields of the API can be given here, too; they are sent "
                    "without a check.",
                "type": new SoftListDataType(new ZohoInventoryContactPersonRequestDataType(), True),
            },
            "billing_address": {
                "display_name": "Billing address",
                "short_desc": "Billing address",
                "desc": "Billing address. Other fields of the API can be given here, too; they are sent without a "
                    "check.",
                "type": new ZohoInventoryAddressRequestDataType().getOrNothingType(),
            },
            "shipping_address": {
                "display_name": "Shipping address",
                "short_desc": "Shipping address",
                "desc": "Shipping address. Other fields of the API can be given here, too; they are sent without a "
                    "check.",
                "type": new ZohoInventoryAddressRequestDataType().getOrNothingType(),
            },
        };

        #! Fields that a request can have, but the form does not: the API has them for a contact person
        const OtherFields = {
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
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreateContactRequest", Fields + OtherFields, True) {
    }
}

#! The request type for updating a contact
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateContactRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "contact_id": {
                "display_name": "Contact",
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
                "type": SoftStringOrNothingType,
            },
            "company_name": {
                "display_name": "Company name",
                "short_desc": "Company name for the contact",
                "desc": "Company name for the contact",
                "type": SoftStringOrNothingType,
            },
            "contact_type": {
                "display_name": "Contact type",
                "short_desc": "Type of contact",
                "desc": "The type of contact",
                "type": SoftStringOrNothingType,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "customer", "desc": "Customer contact"},
                    <AllowedValueInfo>{"value": "vendor", "desc": "Vendor contact"},
                ),
            },
            "payment_terms": {
                "display_name": "Payment terms",
                "short_desc": "Payment terms in days",
                "desc": "Payment terms in days",
                "type": SoftIntOrNothingType,
            },
            "currency_id": {
                "display_name": "Currency",
                "short_desc": "Currency for the contact",
                "desc": "Currency for the contact",
                "type": SoftStringOrNothingType,
                "ref_data": "currencies",
                "depends_on": ("organization_id",),
            },
            "website": {
                "display_name": "Website",
                "short_desc": "Website URL of the contact",
                "desc": "Website URL of the contact",
                "type": SoftStringOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Notes about the contact",
                "desc": "Notes about the contact",
                "type": SoftStringOrNothingType,
            },
            "billing_address": {
                "display_name": "Billing address",
                "short_desc": "Billing address",
                "desc": "Billing address. Other fields of the API can be given here, too; they are sent without a "
                    "check.",
                "type": new ZohoInventoryUpdateAddressRequestDataType().getOrNothingType(),
            },
            "shipping_address": {
                "display_name": "Shipping address",
                "short_desc": "Shipping address",
                "desc": "Shipping address. Other fields of the API can be given here, too; they are sent without a "
                    "check.",
                "type": new ZohoInventoryUpdateAddressRequestDataType().getOrNothingType(),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateContactRequest",
            Fields + ZohoInventoryCreateContactRequestDataType::OtherFields, True, True) {
    }
}

#! The request type for creating a contact person
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreateContactPersonRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "contact_id": {
                "display_name": "Contact",
                "short_desc": "The parent contact",
                "desc": "The parent contact",
                "type": SoftStringType,
                "required": True,
                "ref_data": "contacts",
                "depends_on": ("organization_id",),
            },
            "first_name": {
                "display_name": "First name",
                "short_desc": "First name of the contact person",
                "desc": "First name of the contact person",
                "type": SoftStringType,
                "required": True,
            },
            "last_name": {
                "display_name": "Last name",
                "short_desc": "Last name of the contact person",
                "desc": "Last name of the contact person",
                "type": SoftStringOrNothingType,
            },
            "salutation": {
                "display_name": "Salutation",
                "short_desc": "Salutation",
                "desc": "Salutation",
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
                "short_desc": "Job title or designation",
                "desc": "Job title or designation",
                "type": SoftStringOrNothingType,
            },
            "department": {
                "display_name": "Department",
                "short_desc": "Department",
                "desc": "Department",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreateContactPersonRequest", Fields, True) {
    }
}

#! The request type for updating an item
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateItemRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "item_id": {
                "display_name": "Item",
                "short_desc": "The item to update",
                "desc": "The item to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "items",
                "depends_on": ("organization_id",),
            },
            "name": {
                "display_name": "Name",
                "short_desc": "Item name",
                "desc": "Item name",
                "type": SoftStringOrNothingType,
            },
            "rate": {
                "display_name": "Rate",
                "short_desc": "Selling price of the item",
                "desc": "Selling price of the item",
                "type": SoftFloatOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Item description",
                "desc": "Item description",
                "type": SoftStringOrNothingType,
            },
            "sku": {
                "display_name": "SKU",
                "short_desc": "Stock keeping unit",
                "desc": "Stock keeping unit",
                "type": SoftStringOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "Unit of measurement",
                "type": SoftStringOrNothingType,
            },
            "purchase_rate": {
                "display_name": "Purchase rate",
                "short_desc": "Cost price of the item",
                "desc": "Cost price of the item",
                "type": SoftFloatOrNothingType,
            },
            "purchase_description": {
                "display_name": "Purchase description",
                "short_desc": "Purchase description",
                "desc": "The purchase description of the item",
                "type": SoftStringOrNothingType,
            },
            "reorder_level": {
                "display_name": "Reorder level",
                "short_desc": "Reorder level",
                "desc": "The reorder level/point for the item",
                "type": SoftFloatOrNothingType,
            },
            "vendor_id": {
                "display_name": "Vendor",
                "short_desc": "Preferred vendor",
                "desc": "The preferred vendor for the item",
                "type": SoftStringOrNothingType,
                "ref_data": "vendors",
                "depends_on": ("organization_id",),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateItemRequest", Fields, True, True) {
    }
}

#! The request type for creating an item group
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreateItemGroupRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "group_name": {
                "display_name": "Group name",
                "short_desc": "Name of the item group",
                "desc": "Name of the item group",
                "type": SoftStringType,
                "required": True,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "Unit of measurement",
                "type": SoftStringType,
                "required": True,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Group description",
                "desc": "Group description",
                "type": SoftStringOrNothingType,
            },
            "manufacturer": {
                "display_name": "Manufacturer",
                "short_desc": "Manufacturer name",
                "desc": "Manufacturer name",
                "type": SoftStringOrNothingType,
            },
            "brand": {
                "display_name": "Brand",
                "short_desc": "Brand name",
                "desc": "Brand name",
                "type": SoftStringOrNothingType,
            },
            "attribute_name1": {
                "display_name": "Attribute",
                "short_desc": "The attribute by which the items differ",
                "desc": "The name of the attribute by which the items differ, ex: `Size`",
                "type": SoftStringOrNothingType,
            },
            "items": {
                "display_name": "Items",
                "short_desc": "Items in the group",
                "desc": "List of items in the group with attributes. Other fields of the API can be given here, "
                    "too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryItemGroupItemRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreateItemGroupRequest", Fields, True) {
    }
}

#! The request type for updating an item group
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateItemGroupRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "group_id": {
                "display_name": "Item group",
                "short_desc": "The item group to update",
                "desc": "The item group to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "item_groups",
                "depends_on": ("organization_id",),
            },
            "group_name": {
                "display_name": "Group name",
                "short_desc": "Name of the item group",
                "desc": "Name of the item group",
                "type": SoftStringOrNothingType,
            },
            "unit": {
                "display_name": "Unit",
                "short_desc": "Unit of measurement",
                "desc": "Unit of measurement",
                "type": SoftStringOrNothingType,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Group description",
                "desc": "Group description",
                "type": SoftStringOrNothingType,
            },
            "manufacturer": {
                "display_name": "Manufacturer",
                "short_desc": "Manufacturer name",
                "desc": "Manufacturer name",
                "type": SoftStringOrNothingType,
            },
            "brand": {
                "display_name": "Brand",
                "short_desc": "Brand name",
                "desc": "Brand name",
                "type": SoftStringOrNothingType,
            },
            "attribute_name1": {
                "display_name": "Attribute",
                "short_desc": "The attribute by which the items differ",
                "desc": "The name of the attribute by which the items differ, ex: `Size`",
                "type": SoftStringOrNothingType,
            },
            "items": {
                "display_name": "Items",
                "short_desc": "Items in the group",
                "desc": "List of items in the group with attributes. The documentation of the API names these fields "
                    "of an item for an update, but not how the request says which item is meant. Other fields of the "
                    "API can be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryUpdateItemGroupItemRequestDataType(), True),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateItemGroupRequest", Fields, True, True) {
    }
}

#! The request type for creating an inventory adjustment
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreateItemAdjustmentRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "date": {
                "display_name": "Date",
                "short_desc": "Adjustment date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(),
                "required": True,
            },
            "reason": {
                "display_name": "Reason",
                "short_desc": "Reason for the adjustment",
                "desc": "Reason for the adjustment",
                "type": SoftStringType,
                "required": True,
            },
            "adjustment_type": {
                "display_name": "Adjustment type",
                "short_desc": "Type of adjustment",
                "desc": "The type of inventory adjustment",
                "type": SoftStringType,
                "required": True,
                "allowed_values": (
                    <AllowedValueInfo>{"value": "quantity", "desc": "Quantity adjustment"},
                    <AllowedValueInfo>{"value": "value", "desc": "Value adjustment"},
                ),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Adjustment line items",
                "desc": "List of line items with item_id, quantity_adjusted, etc. The documentation of the API does "
                    "not say how a line item gives the new value if the adjustment type is `value`. Other fields of "
                    "the API can be given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryItemAdjustmentLineItemRequestDataType(), False),
                "required": True,
            },
            "description": {
                "display_name": "Description",
                "short_desc": "Adjustment description",
                "desc": "Adjustment description",
                "type": SoftStringOrNothingType,
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number for the adjustment",
                "desc": "Reference number for the adjustment",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreateItemAdjustmentRequest", Fields, True) {
    }
}

#! The request type for creating a purchase order
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreatePurchaseOrderRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "vendor_id": {
                "display_name": "Vendor",
                "short_desc": "The vendor for this purchase order",
                "desc": "The vendor for this purchase order",
                "type": SoftStringType,
                "required": True,
                "ref_data": "vendors",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Purchase order line items",
                "desc": "List of line items with item_id, rate, quantity, etc. Other fields of the API can be "
                    "given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryPurchaseOrderLineItemRequestDataType(), False),
                "required": True,
            },
            "purchaseorder_number": {
                "display_name": "Purchase order number",
                "short_desc": "Custom purchase order number",
                "desc": "The documentation of the API names the number as required",
                "type": SoftStringOrNothingType,
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Purchase order date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType),
            },
            "delivery_date": {
                "display_name": "Delivery date",
                "short_desc": "Expected delivery date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number",
                "desc": "Reference number",
                "type": SoftStringOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Purchase order notes",
                "desc": "Purchase order notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions",
                "type": SoftStringOrNothingType,
            },
        };

        #! A field that a request can have, but the form does not: the API has it for an update
        const OtherFields = {
            "expected_delivery_date": {
                "display_name": "Expected delivery date",
                "short_desc": "Expected delivery date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType),
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreatePurchaseOrderRequest",
            Fields + OtherFields, True) {
    }
}

#! The request type for updating a purchase order
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdatePurchaseOrderRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "purchaseorder_id": {
                "display_name": "Purchase order",
                "short_desc": "The purchase order to update",
                "desc": "The purchase order to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "purchaseorders",
                "depends_on": ("organization_id",),
            },
            "vendor_id": {
                "display_name": "Vendor",
                "short_desc": "The vendor for this purchase order",
                "desc": "The vendor for this purchase order",
                "type": SoftStringOrNothingType,
                "ref_data": "vendors",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Purchase order line items",
                "desc": "List of line items with item_id, rate, quantity, etc. Other fields of the API can be "
                    "given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryUpdatePurchaseOrderLineItemRequestDataType(), True),
            },
            "purchaseorder_number": {
                "display_name": "Purchase order number",
                "short_desc": "Custom purchase order number",
                "desc": "The documentation of the API names the number as required",
                "type": SoftStringOrNothingType,
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Purchase order date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType, True),
            },
            "delivery_date": {
                "display_name": "Delivery date",
                "short_desc": "Expected delivery date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType, True),
            },
            "expected_delivery_date": {
                "display_name": "Expected delivery date",
                "short_desc": "Expected delivery date",
                "desc": "Date in `yyyy-mm-dd` format; the documentation of the API names this date for an update",
                "type": new ZohoInventoryDateDataType(StringOrNothingType, True),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number",
                "desc": "Reference number",
                "type": SoftStringOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Purchase order notes",
                "desc": "Purchase order notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdatePurchaseOrderRequest", Fields, True, True) {
    }
}

#! The request type for creating a sales order
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryCreateSalesOrderRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for this sales order",
                "desc": "The customer for this sales order",
                "type": SoftStringType,
                "required": True,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Sales order line items",
                "desc": "List of line items with item_id, rate, quantity, etc. Other fields of the API can be "
                    "given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventorySalesOrderLineItemRequestDataType(), False),
                "required": True,
            },
            "salesorder_number": {
                "display_name": "Sales order number",
                "short_desc": "Custom sales order number",
                "desc": "The documentation of the API names the number as required",
                "type": SoftStringOrNothingType,
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Sales order date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType),
            },
            "shipment_date": {
                "display_name": "Shipment date",
                "short_desc": "Expected shipment date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number",
                "desc": "Reference number",
                "type": SoftStringOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage",
                "type": new ZohoInventoryDiscountDataType(),
            },
            "shipping_charge": {
                "display_name": "Shipping charge",
                "short_desc": "Shipping charge amount",
                "desc": "Shipping charge amount",
                "type": SoftFloatOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Sales order notes",
                "desc": "Sales order notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryCreateSalesOrderRequest", Fields, True) {
    }
}

#! The request type for updating a sales order
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateSalesOrderRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "salesorder_id": {
                "display_name": "Sales order",
                "short_desc": "The sales order to update",
                "desc": "The sales order to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "salesorders",
                "depends_on": ("organization_id",),
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for this sales order",
                "desc": "The customer for this sales order",
                "type": SoftStringOrNothingType,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Sales order line items",
                "desc": "List of line items with item_id, rate, quantity, etc. Other fields of the API can be "
                    "given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryUpdateSalesOrderLineItemRequestDataType(), True),
            },
            "salesorder_number": {
                "display_name": "Sales order number",
                "short_desc": "Custom sales order number",
                "desc": "The documentation of the API names the number as required",
                "type": SoftStringOrNothingType,
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Sales order date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType, True),
            },
            "shipment_date": {
                "display_name": "Shipment date",
                "short_desc": "Expected shipment date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType, True),
            },
            "reference_number": {
                "display_name": "Reference number",
                "short_desc": "Reference number",
                "desc": "Reference number",
                "type": SoftStringOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage",
                "type": new ZohoInventoryDiscountDataType(),
            },
            "shipping_charge": {
                "display_name": "Shipping charge",
                "short_desc": "Shipping charge amount",
                "desc": "Shipping charge amount",
                "type": SoftFloatOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Sales order notes",
                "desc": "Sales order notes",
                "type": SoftStringOrNothingType,
            },
            "terms": {
                "display_name": "Terms",
                "short_desc": "Terms and conditions",
                "desc": "Terms and conditions",
                "type": SoftStringOrNothingType,
            },
        };
    }

    #! Creates the type
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateSalesOrderRequest", Fields, True, True) {
    }
}

#! The request type for updating an invoice
/** @since ZohoInventoryDataProvider 1.6
*/
public class ZohoInventoryUpdateInvoiceRequestDataType inherits ZohoInventoryRequestDataType {
    public {
        #! Field definitions without the organization
        const Fields = {
            "invoice_id": {
                "display_name": "Invoice",
                "short_desc": "The invoice to update",
                "desc": "The invoice to update",
                "type": SoftStringType,
                "required": True,
                "ref_data": "invoices",
                "depends_on": ("organization_id",),
            },
            "customer_id": {
                "display_name": "Customer",
                "short_desc": "The customer for this invoice",
                "desc": "The customer for this invoice",
                "type": SoftStringOrNothingType,
                "ref_data": "customers",
                "depends_on": ("organization_id",),
            },
            "line_items": {
                "display_name": "Line items",
                "short_desc": "Invoice line items",
                "desc": "List of line items with item_id, rate, quantity, etc. Other fields of the API can be "
                    "given here, too; they are sent without a check.",
                "type": new SoftListDataType(new ZohoInventoryUpdateInvoiceLineItemRequestDataType(), True),
            },
            "date": {
                "display_name": "Date",
                "short_desc": "Invoice date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType, True),
            },
            "due_date": {
                "display_name": "Due date",
                "short_desc": "Payment due date",
                "desc": "Date in `yyyy-mm-dd` format",
                "type": new ZohoInventoryDateDataType(StringOrNothingType, True),
            },
            "payment_terms": {
                "display_name": "Payment terms",
                "short_desc": "Payment terms in days",
                "desc": "Payment terms in days",
                "type": SoftIntOrNothingType,
            },
            "discount": {
                "display_name": "Discount",
                "short_desc": "Discount amount or percentage",
                "desc": "Discount amount or percentage",
                "type": new ZohoInventoryDiscountDataType(),
            },
            "shipping_charge": {
                "display_name": "Shipping charge",
                "short_desc": "Shipping charge",
                "desc": "The shipping charge on the invoice",
                "type": SoftFloatOrNothingType,
            },
            "notes": {
                "display_name": "Notes",
                "short_desc": "Invoice notes",
                "desc": "Invoice notes",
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
    constructor() : ZohoInventoryRequestDataType("ZohoInventoryUpdateInvoiceRequest", Fields, True, True) {
    }
}
}
