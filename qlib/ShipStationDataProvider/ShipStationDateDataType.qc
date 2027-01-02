# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ShipStationDataProvider module definition

/*  ShipStationDateDataType.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ShipStationDataProvider module
public namespace ShipStationDataProvider {
#! The time zone of the dates that ShipStation gives without an offset
/** ShipStation's API documentation: "The time zone represented in all responses is PST/PDT"
*/
public const ShipStationTimeZone = "America/Los_Angeles";

#! A date of ShipStation: a date, or a text in ShipStation's form
public const ShipStationDateType ShipStationDateType = new ShipStationDateType();

#! A date of ShipStation or no value
public const ShipStationDateOrNothingType ShipStationDateOrNothingType = new ShipStationDateOrNothingType();

#! A date of ShipStation: a date, or a text in ShipStation's form
/** ShipStation gives dates as text in the ISO 8601 form, such as \c "2014-11-18T10:33:01.1900000", without an offset
    in its own time zone, PST/PDT (see @ref ShipStationTimeZone), and takes them in the form
    \c "2016-11-29 23:59:59".  This type accepts a date, and a text in these forms, which it gives as a date: a text
    without an offset is a time in PST/PDT, whatever the time zone of the host is, and one with an offset keeps it.
    A text that is no date is refused.  The time zone data of PST/PDT are read only for a text without an offset: on a
    host that has none, such a text raises \c TZINFO-ERROR, and the module, dates and texts with an offset work.

    The data providers of this module give the dates of ShipStation's replies as dates (see
    @ref ShipStationDateType::convertReply()), so a search condition on such a field can be given as a date or as a
    text in ShipStation's form.
*/
public class ShipStationDateType inherits AbstractDataProviderType {
    public {
        #! The fields of ShipStation's replies that are dates, in the records and in their nested values
        const DateFields = {
            "createDate": True,
            "deliveryDate": True,
            "holdUntilDate": True,
            "lastRefreshAttempt": True,
            "modifyDate": True,
            "orderDate": True,
            "paymentDate": True,
            "refreshDate": True,
            "shipByDate": True,
            "shipDate": True,
            "voidDate": True,
        };
    }

    #! Creates the type
    constructor(*hash<auto> options, *hash<auto> tags) : AbstractDataProviderType(options, tags) {
    }

    #! Returns the type name
    string getName() {
        return "shipstation-date";
    }

    #! Returns the type's display name
    string getDisplayName() {
        return "ShipStation date";
    }

    #! Returns the type's short description
    string getShortDescription() {
        return "Accepts a date, or a text in ShipStation's form, and returns a date";
    }

    #! Returns the description
    string getDesc() {
        return "Accepts a date, or a text in ShipStation's ISO 8601 form, and returns a date; a text without an "
            "offset is a time in ShipStation's time zone, PST/PDT";
    }

    #! Returns the base type for the type, if any
    *Type getValueType() {
        return DateType;
    }

    #! Returns the subtype (for lists or hashes) if there is only one
    *AbstractDataProviderType getElementType() {
        # intentionally empty
    }

    #! Returns the fields of the data structure; if any
    *hash<string, AbstractDataField> getFields() {
        # intentionally empty
    }

    #! Returns a hash of types accepted by this type; keys are type names
    hash<string, bool> getAcceptTypeHash(*bool simple) {
        return {
            Type::Date: True,
            Type::String: True,
        };
    }

    #! Returns a hash of types returned by this type; keys are type names
    hash<string, bool> getReturnTypeHash(*bool simple) {
        return {
            Type::Date: True,
        };
    }

    #! Returns the value as a date
    /** @param value a date, or a text in ShipStation's form

        @return the date

        @throw TYPE-VALUE-ERROR the value is no date and no text in ShipStation's form
        @throw TZINFO-ERROR a text without an offset, and the host has no time zone data for PST/PDT
    */
    auto acceptsValue(auto value) {
        switch (value.typeCode()) {
            case NT_DATE:
                return value;
            case NT_STRING:
                return ShipStationDateType::parse(value);
            default:
                throw "TYPE-VALUE-ERROR", sprintf("Type %s does not accept values of type %y", getName(),
                    value.fullType());
        }
    }

    #! Returns an "or nothing" type equivalent to the current type
    AbstractDataProviderType getOrNothingType() {
        return ShipStationDateOrNothingType;
    }

    #! Returns the date of a text in ShipStation's form
    /** @param text a date in the ISO 8601 form, with or without a time and an offset; without an offset it is a
        time in ShipStation's time zone, PST/PDT

        @return the date

        @throw TYPE-VALUE-ERROR the text is no date in this form
        @throw TZINFO-ERROR a text without an offset, and the host has no time zone data for PST/PDT
    */
    static date parse(string text) {
        if (text =~ /^\d{4}-\d{2}-\d{2}([T ]\d{2}:\d{2}(:\d{2}(\.\d+)?)?)?(Z|[+-]\d{2}(:?\d{2})?)?$/) {
            # a time with an offset is the same instant in every time zone; ShipStation's time zone is made only for a
            # text without one, so that the module and texts with an offset need no time zone data on the host
            # (TZINFO-ERROR is raised here if it has none for the zone)
            *TimeZone zone;
            if (!(text =~ /[T ]\d{2}:\d{2}(:\d{2}(\.\d+)?)?(Z|[+-]\d{2}(:?\d{2})?)$/)) {
                zone = new TimeZone(ShipStationTimeZone);
            }
            try {
                return zone ? zone.date(text) : date(text);
            } catch (hash<ExceptionInfo> ex) {
                # a text in the form that is no date, such as a 13th month
            }
        }
        throw "TYPE-VALUE-ERROR", sprintf("%y is no date in ShipStation's form, such as \"2014-11-18T10:33:01.19\"",
            text);
    }

    #! Returns search conditions with the texts given for the date fields in operators as dates
    /** The search of the data providers of this module compares the dates of the records with the values of the
        conditions; a value given directly for a field is converted by the field's type, and this converts the
        arguments of the search operators (such as \c dp_op_gt() or \c dp_op_between()) given for the fields in
        @ref DateFields in the same way, so a text in ShipStation's form means a time in PST/PDT there as well.

        @param where_cond the search conditions

        @return the conditions with dates in the operators of the date fields

        @throw TYPE-VALUE-ERROR a text given for a date field is no date; the error names the field
    */
    static *hash<auto> convertConditions(*hash<auto> where_cond) {
        if (!where_cond) {
            return where_cond;
        }
        hash<auto> rv = {};
        foreach hash<auto> i in (where_cond.pairIterator()) {
            if (DateFields{i.key} && i.value.typeCode() == NT_HASH && i.value.op) {
                try {
                    rv{i.key} = ShipStationDateType::convertOperator(i.value);
                } catch (hash<ExceptionInfo> ex) {
                    throw ex.err, sprintf("search condition for field %y: %s", i.key, ex.desc);
                }
            } else {
                rv{i.key} = i.value;
            }
        }
        return rv;
    }

    #! Returns a search operator with the texts of its argument as dates
    private:internal static hash<auto> convertOperator(hash<auto> op) {
        switch (op.arg.typeCode()) {
            case NT_STRING:
                # An all-string operator hash can have an inferred string value type; merge to widen.
                return op + {"arg": ShipStationDateType::parse(op.arg)};
            case NT_LIST:
                return op + {"arg": (map $1.typeCode() == NT_STRING ? ShipStationDateType::parse($1) : $1, op.arg)};
            case NT_HASH:
                # a nested operator, such as the argument of dp_op_not()
                if (op.arg.op) {
                    return op + {"arg": ShipStationDateType::convertOperator(op.arg)};
                }
                break;
        }
        return op;
    }

    #! Returns a reply of ShipStation with the dates of the fields in @ref DateFields as dates
    /** The fields are converted in nested values and in lists as well; other values are returned as they are.

        @param value the body of a reply

        @return the body with dates

        @throw TYPE-VALUE-ERROR a date field has a text that is no date; the error names the field
    */
    static auto convertReply(auto value) {
        switch (value.typeCode()) {
            case NT_HASH: {
                hash<auto> rv = {};
                foreach hash<auto> i in (value.pairIterator()) {
                    if (DateFields{i.key} && i.value.typeCode() == NT_STRING) {
                        try {
                            rv{i.key} = ShipStationDateType::parse(i.value);
                        } catch (hash<ExceptionInfo> ex) {
                            throw ex.err, sprintf("field %y of the reply: %s", i.key, ex.desc);
                        }
                    } else {
                        rv{i.key} = ShipStationDateType::convertReply(i.value);
                    }
                }
                return rv;
            }
            case NT_LIST:
                return map ShipStationDateType::convertReply($1), value;
        }
        return value;
    }
}

#! A date of ShipStation or no value
/** See @ref ShipStationDateType
*/
public class ShipStationDateOrNothingType inherits ShipStationDateType {
    #! Creates the type
    constructor(*hash<auto> options, *hash<auto> tags) : ShipStationDateType(options, tags) {
    }

    #! Returns the type name
    string getName() {
        return "*shipstation-date";
    }

    #! Returns the type's display name
    string getDisplayName() {
        return "ShipStation date or nothing";
    }

    #! Returns the type's short description
    string getShortDescription() {
        return "Accepts a date, or a text in ShipStation's form, and returns a date; also accepts and returns no value";
    }

    #! Returns the description
    string getDesc() {
        return "Accepts a date, or a text in ShipStation's ISO 8601 form, and returns a date; a text without an "
            "offset is a time in ShipStation's time zone, PST/PDT; also accepts and returns no value";
    }

    #! Returns the base type for the type, if any
    *Type getValueType() {
        return DateOrNothingType;
    }

    #! Returns a hash of types accepted by this type; keys are type names
    hash<string, bool> getAcceptTypeHash(*bool simple) {
        return {
            Type::Date: True,
            Type::String: True,
            Type::NothingType: True,
            Type::NullType: True,
        };
    }

    #! Returns a hash of types returned by this type; keys are type names
    hash<string, bool> getReturnTypeHash(*bool simple) {
        return {
            Type::Date: True,
            Type::NothingType: True,
        };
    }

    #! Returns the value as a date, or no value
    auto acceptsValue(auto value) {
        if (!exists value || value === NULL) {
            return;
        }
        return ShipStationDateType::acceptsValue(value);
    }

    #! Returns the mandatory type
    AbstractDataProviderType getMandatoryType() {
        return ShipStationDateType;
    }
}
}
