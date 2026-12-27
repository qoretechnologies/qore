# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestSchemaActions module definition

/*  RestSchemaRecordMatcher.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

# contains all public definitions in the RestSchemaActions module
public namespace RestSchemaActions {
# the unique hash of the table provider that finds the records for an update or a delete in this thread, if any
# searchRecordsImpl() has no argument for it, and a subclass can override that method
thread_local *string record_write_table;

# private class
# compares records with the part of a condition that the API does not evaluate
#
# A service sends dates as text, and some services send numbers and boolean values as text too, while the record type
# declares the type that the field has.  A comparison with a field declared as a date, a number or a boolean value
# reads the text as DataProviderCondition does, so that a search finds the records that an update or a delete with the
# same condition is meant for.  The records themselves are not changed.  All other parts of the condition are evaluated
# as the DataProvider module evaluates them
class RestSchemaRecordMatcher {
    private:internal {
        # the operators that compare values, with the operator for the same comparison with its arguments exchanged
        const Comparisons = {
            DP_SEARCH_OP_EQ: DP_SEARCH_OP_EQ,
            DP_SEARCH_OP_NE: DP_SEARCH_OP_NE,
            DP_SEARCH_OP_LT: DP_SEARCH_OP_GT,
            DP_SEARCH_OP_LE: DP_SEARCH_OP_GE,
            DP_SEARCH_OP_GT: DP_SEARCH_OP_LT,
            DP_SEARCH_OP_GE: DP_SEARCH_OP_LE,
            DP_SEARCH_OP_BETWEEN: NOTHING,
            DP_SEARCH_OP_IN: NOTHING,
        };

        # the logical operators
        const Logical = {
            DP_OP_AND: True,
            DP_OP_OR: True,
            DP_SEARCH_OP_NOT: True,
        };

        # the types whose values can arrive as text, with the types that hold such a value
        const ReadableTypes = {
            NT_DATE: {NT_DATE: True},
            NT_INT: Numbers,
            NT_FLOAT: Numbers,
            NT_NUMBER: Numbers,
            NT_BOOLEAN: {NT_BOOLEAN: True},
        };

        const Numbers = {
            NT_INT: True,
            NT_FLOAT: True,
            NT_NUMBER: True,
        };

        # the fields of the records
        *hash<string, AbstractDataField> record_type;

        # if the records are changed or deleted: then a value that cannot be read is an error
        bool write;

        # if the condition compares a field whose value can arrive as text
        bool typed = False;

        # the condition
        hash<auto> root;
    }

    # raises WHERE-ERROR for an update or a delete if the condition has a value that cannot be read as the type of its
    # field
    constructor(hash<DataProviderExpression> cond, *hash<string, AbstractDataField> record_type, bool write) {
        self.record_type = record_type;
        self.write = write;
        root = getNode(AbstractDataProvider::prepareExpression(cond));
    }

    # returns True if the condition compares a field whose value can arrive as text; otherwise there is nothing to do
    # that the DataProvider module does not do
    bool isTyped() {
        return typed;
    }

    # returns True if the record fits the condition; a comparison with a value that cannot be read is unknown, also
    # when it is negated, and a record for which the condition is unknown does not fit
    #
    # raises WHERE-ERROR for an update or a delete if the record has a value that cannot be read as the type of its
    # field
    bool matches(hash<auto> record) {
        return eval(root, record) ?? False;
    }

    # returns the node for a part of the condition; each one has the part itself under "value"
    private:internal hash<auto> getNode(auto value) {
        hash<auto!> rv = {"value": value};
        if (value instanceof hash<DataProviderFieldReference>) {
            # a boolean field used as a condition
            if (getValueTypes(value){NT_BOOLEAN}) {
                typed = True;
                rv += {"op": DP_SEARCH_OP_EQ, "ref": value, "types": ReadableTypes{NT_BOOLEAN}, "args": (True,)};
                rv += prepareLiterals(rv);
            }
            return rv;
        }
        if (!(value instanceof hash<DataProviderExpression>)) {
            return rv;
        }
        string op = OperatorAliasMap{value.exp} ?? value.exp;
        if (Logical{op}) {
            return rv + {"op": op, "parts": (map getNode($1), value.args)};
        }
        if (op == DP_OP_NOT_IN) {
            # the negation of "in" with the same arguments
            hash<auto> node = getNode(<DataProviderExpression>{"exp": DP_SEARCH_OP_IN, "args": value.args});
            return node.ref || node.in_args
                ? rv + {"op": DP_SEARCH_OP_NOT, "parts": (node,)}
                : rv + node{"refs", "others"};
        }
        if (!Comparisons.hasKey(op)) {
            return rv;
        }
        list<auto> args = value.args;
        if (write && op == DP_SEARCH_OP_IN) {
            RestSchemaRecordMatcher::checkElements(args);
        }
        rv += getUnitCheck(op, args);
        *hash<string, bool> types = getValueTypes(args[0]);
        if (!types && Comparisons{op} && (types = getValueTypes(args[1]))) {
            op = Comparisons{op};
            args = (args[1], args[0]);
        }
        if (!types) {
            return rv;
        }
        typed = True;
        rv += {"op": op, "ref": args[0], "types": types, "args": args[1..]};
        return rv + prepareLiterals(rv);
    }

    # raises WHERE-ERROR if the list of "in" or "not in" of an update or a delete has an element without a value, as
    # DataProviderCondition does: without a match it is not known if the field equals it
    private:internal static checkElements(list<auto> args) {
        *hash<DataProviderFieldReference> ref = (select args, $1 instanceof hash<DataProviderFieldReference>)[0];
        if (!ref) {
            return;
        }
        foreach auto value in (RestSchemaRecordMatcher::getBounds(DP_SEARCH_OP_IN, args[1..])) {
            if (RestSchemaRecordMatcher::isUnset(value)) {
                throw "WHERE-ERROR", sprintf("field %y: operator %y cannot compare with a value of type %y in its list for "
                    "an update or a delete", ref.field, DP_SEARCH_OP_IN, value.type());
            }
        }
    }

    # returns the operands to check for each record with checkUnits() or isUnitUnknown(): the fields for dates, numbers
    # or boolean values, and the others
    #
    # raises WHERE-ERROR for an update or a delete that compares a field for a date with a number or a boolean value of
    # the condition, before any record is read
    private:internal *hash<auto> getUnitCheck(string op, list<auto> args) {
        # the question if a field has a value does not depend on the unit of the value
        if ((op == DP_SEARCH_OP_EQ || op == DP_SEARCH_OP_NE)
            && (RestSchemaRecordMatcher::isUnset(args[0]) || RestSchemaRecordMatcher::isUnset(args[1]))) {
            return;
        }
        bool dates = False;
        *list<auto> refs;
        list<auto!> others = ();
        foreach auto arg in (args) {
            *hash<string, bool> types = getValueTypes(arg);
            if (types) {
                push refs, {"ref": arg, "date": types{NT_DATE} ?? False};
                dates = dates || types{NT_DATE};
            } else {
                push others, arg;
            }
        }
        # a search only checks fields for dates
        if (!refs || (!write && !dates)) {
            return;
        }
        if (write && dates && RestSchemaRecordMatcher::hasNumber(others)) {
            RestSchemaRecordMatcher::throwUnitError(refs[0].ref.field);
        }
        typed = True;
        hash<auto!> rv = {"refs": refs, "others": others};
        if (!write && op == DP_SEARCH_OP_IN) {
            rv.in_args = args;
        }
        return rv;
    }

    private:internal static throwUnitError(string field) {
        throw "WHERE-ERROR", sprintf("field %y: a date cannot be compared with a number or a boolean value for an "
            "update or a delete", field);
    }

    # returns True if a value, or an element of a list, is a number or a boolean value
    private:internal static bool hasNumber(list<auto> values) {
        foreach auto value in (values) {
            foreach auto v in (value.typeCode() == NT_LIST ? value : (value,)) {
                if (Numbers{v.typeCode()} || v.typeCode() == NT_BOOLEAN) {
                    return True;
                }
            }
        }
        return False;
    }

    # returns the value of a field, or nothing if the record does not have the field
    private:internal static auto getFieldValue(hash<auto> record, hash<DataProviderFieldReference> ref) {
        string key = (ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field))[0];
        return record.hasKey(key) ? AbstractDataProvider::evalGenericExpressionValue(record, ref) : NOTHING;
    }

    # returns True if a comparison of a search has a field for a date without a value, and a number or a boolean value:
    # a missing value is not a number that could be compared
    private:internal static bool isUnitUnknown(hash<auto> node, hash<auto> record) {
        bool missing = False;
        bool numbers = False;
        foreach hash<auto> i in (node.refs) {
            bool unset = RestSchemaRecordMatcher::isUnset(RestSchemaRecordMatcher::getFieldValue(record, i.ref));
            if (i.date) {
                missing = missing || unset;
            } else if (!unset) {
                numbers = True;
            }
        }
        return missing && (numbers
            || RestSchemaRecordMatcher::hasNumber(RestSchemaRecordMatcher::getArguments(node.others, record)));
    }

    # returns the result of a comparison of a search for which isUnitUnknown() returns True: with "in", a match with
    # another element of the list is known, and without a match the result is unknown
    private:internal *bool evalUnitUnknown(hash<auto> node, hash<auto> record) {
        if (!node.in_args) {
            return;
        }
        auto first = node.in_args[0];
        if (RestSchemaRecordMatcher::isUnset(first instanceof hash<DataProviderFieldReference>
            ? RestSchemaRecordMatcher::getFieldValue(record, first)
            : AbstractDataProvider::evalGenericExpressionValue(record, first))) {
            return;
        }
        list<auto> values = select node.in_args[1..], !(getValueTypes($1){NT_DATE}
            && RestSchemaRecordMatcher::isUnset(RestSchemaRecordMatcher::getFieldValue(record, $1)));
        if (!values) {
            return;
        }
        return eval(getNode(<DataProviderExpression>{"exp": DP_SEARCH_OP_IN, "args": (first,) + values}), record)
            ? True
            : NOTHING;
    }

    # raises WHERE-ERROR if a comparison of an update or a delete has a number in a field for a date, or compares a
    # date with a number or a boolean value: the unit of the number is not known, and a count of milliseconds, read as
    # seconds, is later than any date; a field for a date counts as a date also if the record has no value there
    private:internal static checkUnits(hash<auto> node, hash<auto> record) {
        bool dates = False;
        bool numbers = False;
        # a value in a field is of the type that the field declares, also if it is text
        foreach hash<auto> i in (node.refs) {
            auto value = RestSchemaRecordMatcher::getFieldValue(record, i.ref);
            dates = dates || i.date;
            if (RestSchemaRecordMatcher::isUnset(value)) {
                continue;
            }
            if (!i.date) {
                numbers = True;
                continue;
            }
            if (Numbers{value.typeCode()}) {
                throw "WHERE-ERROR", sprintf("field %y is a date, but a record has a value of type %y there, which "
                    "cannot be compared for an update or a delete, as its unit is not known", i.ref.field,
                    value.type());
            }
        }
        foreach auto value in (RestSchemaRecordMatcher::getArguments(node.others, record)) {
            foreach auto v in (value.typeCode() == NT_LIST ? value : (value,)) {
                if (v.typeCode() == NT_DATE) {
                    dates = True;
                } else if (Numbers{v.typeCode()} || v.typeCode() == NT_BOOLEAN) {
                    numbers = True;
                }
            }
        }
        if (dates && numbers) {
            RestSchemaRecordMatcher::throwUnitError(node.refs[0].ref.field);
        }
    }

    # returns the types of the values of a field if they can arrive as text, or nothing for any other argument
    private:internal *hash<string, bool> getValueTypes(auto arg) {
        if (!(arg instanceof hash<DataProviderFieldReference>)) {
            return;
        }
        *hash<string, AbstractDataField> fields = record_type;
        *AbstractDataProviderType type;
        foreach string key in (arg.field_path ?? AbstractDataProvider::getFieldPath(arg.field)) {
            if (!fields{key}) {
                return;
            }
            type = fields{key}.getType();
            fields = type.getFields();
        }
        if (!type) {
            return;
        }
        *hash<string, bool> rv;
        foreach string code in (keys type.getDirectTypeHash()) {
            if (code == NT_NOTHING || code == NT_NULL) {
                continue;
            }
            # a field that can also have a value of another type holds it as it is
            if (!ReadableTypes{code} || (rv && !rv{code})) {
                return;
            }
            rv = ReadableTypes{code};
        }
        return rv;
    }

    # prepares a comparison whose arguments are all values, as they are the same for each record
    private:internal *hash<auto> prepareLiterals(hash<auto> node) {
        foreach auto arg in (node.args) {
            if (arg instanceof hash<DataProviderFieldReference> || arg instanceof hash<DataProviderExpression>
                || arg instanceof hash<DataProviderTemplateReference>) {
                return;
            }
        }
        hash<auto!> rv = {"bounds": getBounds(node.op, node.args)};
        try {
            rv.cond = getCondition(node, rv.bounds);
        } catch (hash<ExceptionInfo> ex) {
            # a value of another type is compared as it is with a value of the same type
            if (ex.err == "WHERE-ERROR" && !hasText(rv.bounds)) {
                return rv;
            }
            if (write || ex.err != "WHERE-ERROR") {
                rethrow;
            }
            rv.unknown = True;
        }
        return rv;
    }

    # returns the values that a field is compared with; "in" is given with one list or with separate values
    private:internal static list<auto> getBounds(string op, list<auto> args) {
        return op == DP_SEARCH_OP_IN && args.size() == 1 && args[0].typeCode() == NT_LIST ? args[0] : args;
    }

    # returns the comparison as a condition that reads text as the type of the field, or nothing if there is no value to
    # compare with; raises WHERE-ERROR if a value cannot be read
    private:internal *DataProviderCondition getCondition(hash<auto> node, list<auto> bounds) {
        list<auto> args = select bounds, !isUnset($1);
        if (args.size() < bounds.size() && (node.op != DP_SEARCH_OP_IN || !args)) {
            return;
        }
        return DataProviderCondition::prepare(<DataProviderExpression>{
            "exp": node.op,
            "args": (node.ref,) + (node.op == DP_SEARCH_OP_IN ? (args,) : args),
        }, record_type, NOTHING, True);
    }

    private:internal static bool isUnset(auto value) {
        return !exists value || value === NULL;
    }

    private:internal static bool hasUnset(list<auto> values) {
        foreach auto value in (values) {
            if (RestSchemaRecordMatcher::isUnset(value)) {
                return True;
            }
        }
        return False;
    }

    private:internal static bool hasText(list<auto> values) {
        foreach auto value in (values) {
            if (value.typeCode() == NT_STRING) {
                return True;
            }
        }
        return False;
    }

    # returns the values of the arguments of a comparison for a record
    private:internal static list<auto> getArguments(list<auto> args, hash<auto> record) {
        list<auto!> rv = ();
        foreach auto arg in (args) {
            push rv, AbstractDataProvider::evalGenericExpressionValue(record, arg);
        }
        return rv;
    }

    # returns True if a number in a field for a date is compared with dates; a search takes it as the number of seconds
    # since the epoch
    private:internal static bool isEpoch(hash<auto> node, auto value, list<auto> bounds) {
        if (!node.types{NT_DATE} || !Numbers{value.typeCode()}) {
            return False;
        }
        foreach auto bound in (bounds) {
            if (bound.typeCode() != NT_DATE) {
                return False;
            }
        }
        return True;
    }

    # compares a value that is not text with the values of the condition as they were read
    private:internal static bool compare(hash<auto> node, DataProviderCondition cond, hash<auto> record) {
        auto arg = cond.getTerms()[0].arg;
        list<auto> args = node.op == DP_SEARCH_OP_BETWEEN || node.op == DP_SEARCH_OP_IN ? arg : (arg,);
        # a number is compared with the time that a date has in its own time zone
        TimeZone utc(0);
        args = map $1.typeCode() == NT_DATE && $1.absolute() ? utc.date($1) : $1, args;
        return AbstractDataProvider::evalGenericExpression(record, <DataProviderExpression>{
            "exp": node.op,
            "args": (node.ref,) + (node.op == DP_SEARCH_OP_IN ? (args,) : args),
        }).val();
    }

    # returns the result of a logical operator for a record, or nothing if it is unknown
    private:internal *bool evalLogical(hash<auto> node, hash<auto> record) {
        if (node.op == DP_SEARCH_OP_NOT) {
            *bool rv = eval(node.parts[0], record);
            return exists rv ? !rv : NOTHING;
        }
        # the value that decides the result: False for "and", True for "or"
        bool decides = node.op == DP_OP_OR;
        bool unknown = False;
        foreach hash<auto> part in (node.parts) {
            *bool rv = eval(part, record);
            if (!exists rv) {
                unknown = True;
            } else if (rv == decides) {
                return decides;
            }
        }
        return unknown ? NOTHING : !decides;
    }

    # returns the result of a part of the condition for a record, or nothing if it is unknown
    private:internal *bool eval(hash<auto> node, hash<auto> record) {
        if (node.hasKey("parts")) {
            return evalLogical(node, record);
        }
        if (node.unknown) {
            return;
        }
        if (node.refs) {
            if (write) {
                RestSchemaRecordMatcher::checkUnits(node, record);
            } else if (RestSchemaRecordMatcher::isUnitUnknown(node, record)) {
                return evalUnitUnknown(node, record);
            }
        }
        if (node.ref) {
            auto value = AbstractDataProvider::evalGenericExpressionValue(record, node.ref);
            if (!isUnset(value)) {
                list<auto> bounds = node.bounds ?? getBounds(node.op, getArguments(node.args, record));
                bool text = value.typeCode() == NT_STRING;
                if (text || hasText(bounds) || isEpoch(node, value, bounds)) {
                    try {
                        *DataProviderCondition cond = node.cond ?? getCondition(node, bounds);
                        if (cond) {
                            bool rv = text ? cond.fits(record) : compare(node, cond, record);
                            # with an element without a value in the list of "in", it is not known that the field
                            # equals none of them
                            return rv || !hasUnset(bounds) ? rv : NOTHING;
                        }
                    } catch (hash<ExceptionInfo> ex) {
                        if (write || ex.err != "WHERE-ERROR") {
                            rethrow;
                        }
                        return;
                    }
                }
            }
        }
        # a value or an expression without a result is false, as in the DataProvider module
        return AbstractDataProvider::evalGenericExpressionValue(record, node.value).val();
    }
}

# private class
# gives the records of another iterator that fit a condition
class RestSchemaMatchingRecordIterator inherits Qore::AbstractIterator {
    private:internal {
        AbstractIterator i;
        RestSchemaRecordMatcher matcher;
    }

    constructor(AbstractIterator i, RestSchemaRecordMatcher matcher) {
        self.i = i;
        self.matcher = matcher;
    }

    bool next() {
        while (i.next()) {
            if (matcher.matches(i.getValue())) {
                return True;
            }
        }
        return False;
    }

    bool valid() {
        return i.valid();
    }

    auto getValue() {
        return i.getValue();
    }
}
}
