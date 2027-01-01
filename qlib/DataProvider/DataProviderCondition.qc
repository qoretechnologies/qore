# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProviderCondition class definition

/* DataProviderCondition.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
#! One comparison, or one logical operator, of a condition prepared with @ref DataProviderCondition::prepare()
/** @since DataProvider 3.44
*/
public hashdecl DataProviderConditionTerm {
    #! The operator: a comparison, \c "&&", \c "||" or \c "!"
    string op;

    #! The name of the field as it is written in error messages
    string field;

    #! The keys that lead to the value in the record
    *list<string> path;

    #! The checked argument of a comparison; a list for \c "between" and \c "in"
    auto arg;

    #! The argument of a comparison of equality or order as it was given, before text was read as a number
    auto given;

    #! The type codes of the field's values; @ref nothing if the type is not known
    *hash<string, bool> value_types;

    #! Options for \c "regex"
    int regex_options = 0;

    #! @ref True if \c "startsWith", \c "endsWith" or \c "contains" ignores case; \c arg is then in upper case
    bool ignore_case = False;

    #! The locale options for \c "startsWith", \c "endsWith" or \c "contains", if any
    *hash<auto> locale_options;

    #! The operands of a logical operator
    *list<hash<DataProviderConditionTerm>> parts;
}

#! A checked condition of an update or a delete that is compared with the records locally
/** An update or a delete must never treat a condition that cannot be evaluated as one that fits every record, or as one
    that fits none.  prepare() checks the whole condition once, before anything is read or changed, and refuses what
    cannot be evaluated; fits() then compares each record with the prepared condition.  An object of this class can only
    be created by prepare() and cannot be changed.

    @par Example:
    @code{.py}
private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
    *DataProviderCondition cond = DataProviderCondition::prepare(where_cond, getRecordTypeImpl());
    # ... only now read the records, and delete those for which this returns True:
    #     !cond || cond.fits(record)
}
    @endcode

    @par Rules
    - no condition, or an empty hash as the whole condition, means all records, as in
      @ref AbstractDataProvider::deleteRecords(); a provider can refuse it where all records are too much at stake, as
      the model registry does for the deletion of a whole model
    - @ref nothing and @ref null as a value mean "has no value": they fit a field that has no value and nothing else,
      and no other value fits a field that has no value; they must be written in the condition: a template reference
      without a value is refused, so that a missing input is not taken for "has no value"
    - a value must have the type of the field; text that is a number or an ISO-8601 date, and the text \c "true" or
      \c "false", is accepted for a field of that type
    - a date is compared as a date even if the record holds it as ISO-8601 text; text without a time zone is in the
      current time zone; a relative date, such as \c 5D, can only be compared with a relative date
    - numbers are compared by their exact values if one of them is a whole number; a decimal number is compared with a
      floating-point number as a floating-point number; a search compares these two by 15 digits, so the condition is
      refused if the record's number is so near to the given one that a search with the same operator has another
      result.  One such record refuses the whole update or delete, also with \c "<" and \c ">".  Text stands for the
      number that it holds, as in a search (see @ref dpql_number_float).  Text with up to 15 characters and without an
      exponent stands for the same floating-point number in both and is not refused
    - a text field that accepts numbers is compared with a number as a number: the text \c "5.0" is equal to \c 5, and
      \c "10" is not less than \c 9.  Text that is not a number is not equal to one, and has no order to it: the update
      or delete is refused.  Two texts are compared as text
    - a boolean value is compared with a boolean value; the numbers \c 1 and \c 0 and the text \c "true" and
      \c "false" in a record are the values of a boolean field that is stored in another type
    - a value of a record that cannot be read as the type of the field, such as text that is not a number in a number
      field, is neither equal nor not equal to the value of the condition, so the condition is refused, also with
      \c "!=" and in \c "not"; a number, a date or a boolean value in the condition is also not compared with a value of
      another type if the type of the field is not known.  Empty text in a record is not equal to a number or a date
    - an expression can also have the operators \c "notIn", which is \c "in" with \c "not", \c "isNull" and
      \c "isNotNull", which ask if the field has a value, \c "like", \c "startsWith", \c "endsWith" and
      \c "contains"; the last four compare text.  \c "startsWith", \c "endsWith" and \c "contains" take the option to
      ignore case or the locale options as in a search; an empty text, which each text contains, is refused in an
      update or a delete
    - a field that has no value is compared with a value as in SQL: the result of every operator, also of \c "!=", is
      unknown, \c "not" keeps it unknown, and only a condition that is true fits.  To find such records as well, write
      it in the condition: <tt>\@name != "x" || \@name == null</tt> (see
      @ref AbstractDataProvider::evalGenericCondition())
    - \c "between" includes both bounds; if the first one is greater than the second one, the condition is refused
    - \c "in" compares with each element of its list; an empty list is refused in an update or a delete: skip the
      operation if the selection is empty.  In a search, it fits no record
    - a hash as a value fits if each of its keys fits; no operator accepts a hash
    - a list as a value fits a list with the same elements in the same order; the elements are compared with their
      types, so \c "1" and @ref True do not equal \c 1, and a hash in a list equals one with the same
      keys and values, where a key without a value equals a missing key

    Error messages name the field, the operator and the types, but never a value of the condition or of a record.

    @since DataProvider 3.44
*/
public final class DataProviderCondition {
    private:internal {
        #! The condition with each template reference replaced by its value
        hash<auto> cond;

        #! The comparisons; a record fits if all of them fit
        list<hash<DataProviderConditionTerm>> terms;

        #! Operators that compare the order of values
        const OrderOps = {
            DP_SEARCH_OP_LT: True,
            DP_SEARCH_OP_LE: True,
            DP_SEARCH_OP_GT: True,
            DP_SEARCH_OP_GE: True,
        };

        #! Operators that only an expression can have
        const ExpressionOps = {
            DP_OP_NOT_IN: True,
            DP_OP_IS_NULL: True,
            DP_OP_IS_NOT_NULL: True,
            DP_OP_LIKE: True,
            DP_OP_STARTS_WITH: True,
            DP_OP_ENDS_WITH: True,
            DP_OP_CONTAINS: True,
        };

        #! The keys of an operator hash
        const OperatorKeys = {
            "op": True,
            "arg": True,
            "op_args": True,
        };

        #! Whole numbers from here on can be lost in a floating-point number
        const MaxExactFloat = 9007199254740992.0;
    }

    #! Creates the object; only prepare() does it, after the condition has been checked
    private:internal constructor(hash<auto> cond, list<hash<DataProviderConditionTerm>> terms) {
        self.cond = cond;
        self.terms = terms;
    }

    #! Returns the condition with each template reference replaced by its value
    hash<auto> getCondition() {
        return cond;
    }

    #! Returns the terms of the condition; a record fits if all of them fit
    list<hash<DataProviderConditionTerm>> getTerms() {
        return terms;
    }

    #! Returns all comparisons of the condition, also those inside logical operators
    /** Use this method to check the names of fields, as a logical operator has no path of its own
    */
    list<hash<DataProviderConditionTerm>> getComparisons() {
        return DataProviderCondition::getComparisonsOf(terms);
    }

    #! Checks a condition, resolves its template references, and returns it prepared for fits()
    /** Each template reference is resolved exactly once.

        @param where_cond the condition: a hash of field names and values, where a value can be an operator made with a
        \c dp_op_*() function, or a @ref DataProviderExpression with logical and comparison operators, where the first
        argument of a comparison is a field
        @param record_type the fields of the record, if known; without them, field names and types are not checked
        @param template_context optional context for the resolution of template references
        @param search @ref True if the condition is used for a search only: \c "in" with an empty list then fits no
        record, and a template reference without a value is the value @ref nothing, instead of an error

        @return the prepared condition, or @ref nothing if there is no condition

        @throw WHERE-ERROR the condition cannot be evaluated; the description names the field:
        - a field name with a dot, or a field that the record type does not have
        - an empty hash as a value, a hash for a field that is not a hash, or a list for a field that is not a list
        - a value whose type is not the type of the field
        - an operator that is not known, that is inside a hash, that has unknown keys, or whose arguments are missing or
          cannot be used
        - a template reference without a value, or whose value contains a template reference
        - more levels or places than an expression can have (@ref dpql_levels, @ref dpql_places); the values of template
          references are counted (since %DataProvider 3.71)
        @throw TEMPLATE-RESOLUTION-ERROR a template reference cannot be resolved; the description names the field, but
        not the reason, which could contain a value; a sandbox or security policy denial and an error that ended the
        work of the thread (see @ref AbstractDataProviderType::isCheckEnded()) have their own code
    */
    static *DataProviderCondition prepare(*hash<auto> where_cond, *hash<string, AbstractDataField> record_type,
            *hash<auto> template_context, bool search = False) {
        if (!where_cond) {
            return;
        }
        # the methods below call themselves for each level and read each value once for each of its places
        int places = 0;
        if (*string problem = DpqlParser::addPlaces(where_cond, \places)) {
            throw "WHERE-ERROR", problem;
        }
        if (where_cond instanceof hash<DataProviderExpression>) {
            int before = places;
            hash<auto> exp = DataProviderCondition::resolveExpression(cast<hash<DataProviderExpression>>(where_cond),
                template_context, search, \places);
            if (places > before) {
                DataProviderCondition::checkResolved(exp);
            }
            return new DataProviderCondition(exp,
                (DataProviderCondition::getExpressionTerm(exp, record_type, search),));
        }

        # check the names first, so that no template callback is called for a condition with an invalid name
        foreach string key in (keys where_cond) {
            DataProviderCondition::getField(key, key, record_type);
        }
        hash<auto!> cond = {};
        list<hash<DataProviderConditionTerm>> terms = ();
        foreach hash<auto> i in (where_cond.pairIterator()) {
            list<string> path = (i.key,);
            *AbstractDataProviderType type = DataProviderCondition::getField(i.key, i.key, record_type);
            int before = places;
            if (DataProviderCondition::isOperator(i.value, type)) {
                hash<auto> op = DataProviderCondition::resolveOperator(i.key, i.value, template_context, search,
                    \places);
                if (places > before) {
                    DataProviderCondition::checkResolved(op);
                }
                cond{i.key} = op;
                push terms, DataProviderCondition::getOperatorTerm(i.key, path, op, type, search);
                continue;
            }
            cond{i.key} = DataProviderCondition::resolve(i.key, i.value, template_context, search, \places);
            if (places > before) {
                DataProviderCondition::checkResolved(cond{i.key});
            }
            terms += DataProviderCondition::getValueTerms(i.key, path, cond{i.key}, type);
        }
        return new DataProviderCondition(cond, terms);
    }

    #! Returns @ref True if the record fits the condition
    /** @param record the record

        @return @ref True if the record fits

        @throw WHERE-ERROR the record has a value that cannot be compared with the condition, such as text that is not a
        number in a field that is compared with a number
    */
    bool fits(hash<auto> record) {
        foreach hash<DataProviderConditionTerm> term in (terms) {
            if (!(DataProviderCondition::evalTerm(record, term) ?? False)) {
                return False;
            }
        }
        return True;
    }

    #! Returns the comparisons in the terms
    private static list<hash<DataProviderConditionTerm>> getComparisonsOf(
            list<hash<DataProviderConditionTerm>> terms) {
        list<hash<DataProviderConditionTerm>> rv = ();
        foreach hash<DataProviderConditionTerm> term in (terms) {
            if (term.parts) {
                rv += DataProviderCondition::getComparisonsOf(term.parts);
            } else {
                push rv, term;
            }
        }
        return rv;
    }

    #! Maps an operator name or alias to the canonical condition operator name
    private static string canonicalOp(string op) {
        string rv = OperatorAliasMap{op} ?? op;
        return rv == DP_OP_REGEX_MATCH ? DP_SEARCH_OP_REGEX : rv;
    }

    #! Returns the name of an operator for an error message; the name of an unknown one can be a value
    private static string getOpName(auto op) {
        if (op.typeCode() != NT_STRING) {
            return "an unknown operator";
        }
        string canon = DataProviderCondition::canonicalOp(op);
        return DefaultGenericSearchOpMap{canon} || OperatorAliasMap{op} || canon == DP_OP_AND || canon == DP_OP_OR
            || ExpressionOps{canon}
            ? sprintf("operator %y", op)
            : "an unknown operator";
    }

    #! Returns @ref True if the value is a typed or normalized template reference
    private static bool isTemplateReference(auto val) {
        return val instanceof hash<DataProviderTemplateReference>
            || (val.typeCode() == NT_HASH
                && val.hasKey("tmpl_context") && val.tmpl_context.typeCode() == NT_STRING
                && val.hasKey("tmpl_value") && val.tmpl_value.typeCode() == NT_STRING
                && val.hasKey("raw") && val.raw.typeCode() == NT_STRING);
    }

    #! Returns @ref True if there is a template reference anywhere in the value
    private static bool hasTemplateReference(auto val) {
        if (DataProviderCondition::isTemplateReference(val)) {
            return True;
        }
        switch (val.typeCode()) {
            case NT_LIST:
                foreach auto elem in (val) {
                    if (DataProviderCondition::hasTemplateReference(elem)) {
                        return True;
                    }
                }
                break;
            case NT_HASH:
                foreach hash<auto> i in (val.pairIterator()) {
                    if (DataProviderCondition::hasTemplateReference(i.value)) {
                        return True;
                    }
                }
                break;
        }
        return False;
    }

    #! Returns @ref True if there is @ref nothing or @ref null anywhere in the value
    private static bool hasUnset(auto val) {
        switch (val.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
                return True;
            case NT_LIST:
                foreach auto elem in (val) {
                    if (DataProviderCondition::hasUnset(elem)) {
                        return True;
                    }
                }
                break;
            case NT_HASH:
                foreach hash<auto> i in (val.pairIterator()) {
                    if (DataProviderCondition::hasUnset(i.value)) {
                        return True;
                    }
                }
                break;
        }
        return False;
    }

    #! Checks the levels of a part of the condition with the values of its template references
    /** The value of a template reference can have as many levels as allowed itself; its places have been counted
    */
    private static checkResolved(auto val) {
        if (*string problem = DpqlParser::getLevelProblem(val)) {
            throw "WHERE-ERROR", problem;
        }
    }

    #! Returns the value with each template reference in it replaced by its value
    /** The places of the values of template references are added to \a places
    */
    private static auto resolve(string field, auto val, *hash<auto> template_context, bool search,
            reference<int> places) {
        if (DataProviderCondition::isTemplateReference(val)) {
            auto rv;
            try {
                rv = AbstractDataProvider::evalGenericExpressionValue({},
                    cast<hash<DataProviderTemplateReference>>(val), template_context);
            } catch (hash<ExceptionInfo> ex) {
                # the error is raised by code that has the value, so nothing of it is given on; a sandbox or security
                # policy denial and an error that ended the work of the thread keep their code
                throw dp_raise_unchanged(ex.err) ? ex.err : "TEMPLATE-RESOLUTION-ERROR", sprintf(
                    "field %y: a template reference in the condition cannot be resolved", field);
            }
            if (*string problem = DpqlParser::addPlaces(rv, \places)) {
                throw "WHERE-ERROR", sprintf("field %y: the condition cannot be used with the value of a template "
                    "reference: %s", field, problem);
            }
            if (DataProviderCondition::hasTemplateReference(rv)) {
                throw "WHERE-ERROR", sprintf("field %y: the value of a template reference contains a template "
                    "reference, which is not resolved", field);
            }
            if (!search && DataProviderCondition::hasUnset(rv)) {
                throw "WHERE-ERROR", sprintf("field %y: a template reference has no value; write NOTHING in the "
                    "condition to compare with \"no value\"", field);
            }
            return rv;
        }
        switch (val.typeCode()) {
            case NT_LIST: {
                list<auto!> rv = ();
                foreach auto elem in (val) {
                    # most values in a long list are neither: nothing can be replaced in them
                    int type = elem.typeCode();
                    push rv, type == NT_HASH || type == NT_LIST
                        ? DataProviderCondition::resolve(field, elem, template_context, search, \places)
                        : elem;
                }
                return rv;
            }
            case NT_HASH: {
                if (DataProviderCondition::isTypedExpression(val)) {
                    return val;
                }
                hash<auto!> rv = {};
                foreach hash<auto> i in (val.pairIterator()) {
                    rv{i.key} = DataProviderCondition::resolve(field + "." + i.key, i.value, template_context, search,
                        \places);
                }
                return rv;
            }
        }
        return val;
    }

    #! Returns an operator hash with the template references in its argument replaced by their values
    private static hash<auto> resolveOperator(string field, hash<auto> op, *hash<auto> template_context, bool search,
            reference<int> places) {
        if (exists (select keys op, !OperatorKeys{$1})[0]) {
            throw "WHERE-ERROR", sprintf("field %y: %s has keys other than \"op\" and \"arg\"", field,
                DataProviderCondition::getOpName(op.op));
        }
        hash<auto!> rv = {"op": op.op};
        if (op.hasKey("arg")) {
            # the operand of "not" is another operator
            if (DataProviderCondition::isOperator(op.arg)) {
                rv.arg = DataProviderCondition::resolveOperator(field, op.arg, template_context, search, \places);
            } else {
                rv.arg = DataProviderCondition::resolve(field, op.arg, template_context, search, \places);
                if (DataProviderCondition::isOperator(rv.arg)) {
                    throw "WHERE-ERROR", sprintf("field %y: the value of a template reference is an operator, which is "
                        "not evaluated", field);
                }
            }
        }
        return rv;
    }

    #! Returns an expression with the template references in its arguments replaced by their values
    private static hash<auto> resolveExpression(hash<DataProviderExpression> exp, *hash<auto> template_context,
            bool search, reference<int> places) {
        string field = DataProviderCondition::getOpName(exp.exp);
        list<auto!> args = ();
        foreach auto arg in (exp.args) {
            if (arg instanceof hash<DataProviderFieldReference>) {
                field = arg.field;
                push args, arg;
            } else if (arg instanceof hash<DataProviderExpression>) {
                push args, DataProviderCondition::resolveExpression(cast<hash<DataProviderExpression>>(arg),
                    template_context, search, \places);
            } else {
                push args, DataProviderCondition::resolve(field, arg, template_context, search, \places);
            }
        }
        return {
            "exp": exp.exp,
            "args": args,
        };
    }

    #! Returns @ref True if the value is an expression or a field reference
    private static bool isTypedExpression(auto val) {
        return val instanceof hash<DataProviderExpression> || val instanceof hash<DataProviderFieldReference>;
    }

    #! Returns @ref True if the value is an operator hash, whether or not the operator is known
    /** A hash with only a key \c op is data unless the operator is known, and so is any hash whose field is declared
        with a key \c op
    */
    private static bool isOperator(auto val, *AbstractDataProviderType type) {
        if (val instanceof hash<SearchOperatorInfo>) {
            return True;
        }
        return val.typeCode() == NT_HASH && !DataProviderCondition::isTypedExpression(val)
            && val.hasKey("op") && val.op.typeCode() == NT_STRING
            && (val.hasKey("arg") || DefaultGenericSearchOpMap{DataProviderCondition::canonicalOp(val.op)})
            && !(type && type.getFields(){"op"});
    }

    #! Returns the type of a field after checking its name
    private static *AbstractDataProviderType getField(string field, string key,
            *hash<string, AbstractDataField> fields) {
        if (!AbstractDataProvider::isPlainFieldPath(key)) {
            throw "WHERE-ERROR", sprintf("field %y: a field path is not supported in a condition of an update or "
                "delete; use a nested hash condition instead", field);
        }
        if (!fields) {
            return;
        }
        *AbstractDataField f = fields{key};
        if (!f) {
            throw "WHERE-ERROR", sprintf("field %y is not a field of the record and cannot be used in a condition; "
                "known fields: %y", field, keys fields);
        }
        return f.getType();
    }

    #! Returns the type codes that a field accepts; \c NT_ALL if it accepts any value or if its type is not known
    private static hash<string, bool> getTypeCodes(*AbstractDataProviderType type) {
        return (type ? type.getValueTypeCodes() : NOTHING) ?? {NT_ALL: True};
    }

    #! Returns the terms for a field that is given with a value and no operator
    private static list<hash<DataProviderConditionTerm>> getValueTerms(string field, list<string> path, auto val,
            *AbstractDataProviderType type) {
        if (val.typeCode() != NT_HASH) {
            return (<DataProviderConditionTerm>{
                "op": DP_SEARCH_OP_EQ,
                "field": field,
                "path": path,
                "arg": DataProviderCondition::checkValue(field, DP_SEARCH_OP_EQ, val, type),
                "given": val,
                "value_types": type ? type.getValueTypeCodes() : NOTHING,
            },);
        }
        DataProviderCondition::checkHash(field, val, type);
        *hash<string, AbstractDataField> fields = type ? type.getFields() : NOTHING;
        list<hash<DataProviderConditionTerm>> rv = ();
        foreach hash<auto> i in (val.pairIterator()) {
            string name = field + "." + i.key;
            rv += DataProviderCondition::getValueTerms(name, path + i.key, i.value,
                DataProviderCondition::getField(name, i.key, fields));
        }
        return rv;
    }

    #! Checks a hash that is a value in a condition; its keys are checked by the caller
    private static checkHash(string field, hash<auto> val, *AbstractDataProviderType type) {
        if (DataProviderCondition::isTypedExpression(val)) {
            throw "WHERE-ERROR", sprintf("field %y: an expression cannot be used as a value in a condition", field);
        }
        if (DataProviderCondition::isOperator(val, type)) {
            throw "WHERE-ERROR", sprintf("field %y: %s cannot be used here; an operator is only evaluated as the value "
                "of a top-level field", field, DataProviderCondition::getOpName(val.op));
        }
        hash<string, bool> codes = DataProviderCondition::getTypeCodes(type);
        if (!codes{NT_HASH} && !codes{NT_ALL}) {
            throw "WHERE-ERROR", sprintf("field %y of type %y has no nested fields and cannot be compared with a hash",
                field, type.getName());
        }
        if (!val) {
            throw "WHERE-ERROR", sprintf("field %y cannot be compared with an empty hash", field);
        }
    }

    #! Returns the term for an operator hash whose template references have been resolved
    private static hash<DataProviderConditionTerm> getOperatorTerm(string field, list<string> path, hash<auto> cmd,
            *AbstractDataProviderType type, bool search) {
        string op = DataProviderCondition::canonicalOp(cmd.op);
        if (!DefaultGenericSearchOpMap{op}) {
            throw "WHERE-ERROR", sprintf("field %y: unknown operator; known operators: %y", field,
                keys DefaultGenericSearchOpMap);
        }
        if (!cmd.hasKey("arg")) {
            throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", field, cmd.op);
        }
        if (op == DP_SEARCH_OP_NOT) {
            if (!DataProviderCondition::isOperator(cmd.arg)) {
                throw "WHERE-ERROR", sprintf("field %y: the argument of operator %y must be another operator; got "
                    "type %y", field, cmd.op, cmd.arg.type());
            }
            return <DataProviderConditionTerm>{
                "op": op,
                "field": field,
                "parts": (DataProviderCondition::getOperatorTerm(field, path, cmd.arg, type, search),),
            };
        }
        return DataProviderCondition::getComparisonTerm(field, path, op, cmd.arg, type, search);
    }

    #! Returns the term for a comparison operator after checking the number and the types of its arguments
    private static hash<DataProviderConditionTerm> getComparisonTerm(string field, list<string> path, string op,
            auto arg, *AbstractDataProviderType type, bool search) {
        hash<DataProviderConditionTerm> rv = <DataProviderConditionTerm>{
            "op": op,
            "field": field,
            "path": path,
            "given": arg,
            "value_types": type ? type.getValueTypeCodes() : NOTHING,
        };
        switch (op) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
                # a hash given as a value fits if its keys fit, but two hashes are only equal with all keys
                if (arg.typeCode() == NT_HASH) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y cannot compare with a hash; use a nested hash "
                        "condition without an operator instead", field, op);
                }
                rv.arg = DataProviderCondition::checkValue(field, op, arg, type);
                break;

            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
                rv.arg = DataProviderCondition::checkOrderValue(field, op, arg, type);
                break;

            case DP_SEARCH_OP_BETWEEN: {
                if (arg.typeCode() != NT_LIST || arg.size() != 2) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y needs a list of two values; got %s", field, op,
                        DataProviderCondition::getArgType(arg));
                }
                auto lower = DataProviderCondition::checkOrderValue(field, op, arg[0], type);
                auto upper = DataProviderCondition::checkOrderValue(field, op, arg[1], type);
                *list<auto> pair = DataProviderCondition::getComparable(field, lower, upper);
                if (!pair || pair[0] > pair[1]) {
                    throw "WHERE-ERROR", sprintf("field %y: the first value of operator %y must not be greater than "
                        "the second one, and both must have types that can be compared; got %s", field, op,
                        DataProviderCondition::getArgType(arg));
                }
                rv.arg = (lower, upper);
                break;
            }

            case DP_SEARCH_OP_IN: {
                if (arg.typeCode() != NT_LIST) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y needs a list of values; got type %y", field, op,
                        arg.type());
                }
                if (!arg && !search) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y has an empty list; skip the operation if the "
                        "selection is empty", field, op);
                }
                list<auto!> values = ();
                foreach auto elem in (arg) {
                    if (DataProviderCondition::isUnset(elem) || elem.typeCode() == NT_HASH) {
                        throw "WHERE-ERROR", sprintf("field %y: operator %y cannot compare with a value of type %y in "
                            "its list", field, op, elem.type());
                    }
                    push values, DataProviderCondition::checkValue(field, op, elem, type);
                }
                rv.arg = values;
                break;
            }

            case DP_SEARCH_OP_REGEX: {
                auto pattern = arg;
                auto raw_opts = 0;
                if (arg.typeCode() == NT_LIST) {
                    pattern = arg[0];
                    raw_opts = arg[1] ?? 0;
                    if (arg.size() > 2) {
                        throw "WHERE-ERROR", sprintf("field %y: operator %y needs a pattern and optional options; got "
                            "%s", field, op, DataProviderCondition::getArgType(arg));
                    }
                }
                if (pattern.typeCode() != NT_STRING || !pattern.val()) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y needs a pattern that is not empty; got %s",
                        field, op, DataProviderCondition::getArgType(arg));
                }
                int options = 0;
                if (raw_opts.typeCode() == NT_INT) {
                    if (raw_opts < 0 || (raw_opts & ~ValidRegexOptMask)) {
                        throw "WHERE-ERROR", sprintf("field %y: operator %y has invalid regex option bits",
                            field, op);
                    }
                    options = raw_opts;
                } else if (raw_opts.typeCode() == NT_LIST) {
                    foreach auto opt in (raw_opts) {
                        if (opt.typeCode() != NT_STRING || !RegexOpts.hasKey(opt)
                                || (RegexOpts{opt} & ~ValidRegexOptMask)) {
                            throw "WHERE-ERROR", sprintf("field %y: operator %y has an invalid regex option of type %y",
                                field, op, opt.type());
                        }
                        options |= RegexOpts{opt};
                    }
                } else {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y needs integer or list options; got %s",
                        field, op, DataProviderCondition::getArgType(arg));
                }
                DataProviderCondition::checkTextField(field, op, type);
                string optimized = dp_optimize_like_regex(pattern, options);
                try {
                    bool valid = regex("", optimized, options);
                    remove valid;
                } catch (hash<ExceptionInfo> ex) {
                    throw dp_raise_unchanged(ex.err) ? ex.err : "WHERE-ERROR", sprintf("field %y: operator %y has "
                        "an invalid pattern: %s", field, op, ex.err);
                }
                rv.arg = optimized;
                rv.regex_options = options;
                break;
            }

            default:
                throw "WHERE-ERROR", sprintf("field %y: %s is not supported in a condition of an update or delete",
                    field, DataProviderCondition::getOpName(op));
        }
        return rv;
    }

    #! Returns the term for an expression whose template references have been resolved
    private static hash<DataProviderConditionTerm> getExpressionTerm(hash<auto> exp,
            *hash<string, AbstractDataField> record_type, bool search) {
        string op = DataProviderCondition::canonicalOp(exp.exp);
        list<auto> args = exp.args;
        if (op == DP_OP_AND || op == DP_OP_OR || op == DP_SEARCH_OP_NOT) {
            if (!args || (op == DP_SEARCH_OP_NOT && args.size() != 1)) {
                throw "WHERE-ERROR", sprintf("operator %y has %d arguments", exp.exp, args.size());
            }
            list<hash<DataProviderConditionTerm>> parts = ();
            foreach auto arg in (args) {
                if (arg.typeCode() != NT_HASH || !arg.hasKey("exp")) {
                    throw "WHERE-ERROR", sprintf("the arguments of operator %y must be comparisons; got type %y",
                        exp.exp, arg.type());
                }
                push parts, DataProviderCondition::getExpressionTerm(arg, record_type, search);
            }
            return <DataProviderConditionTerm>{
                "op": op,
                "field": (map $1.field, parts).join(", "),
                "parts": parts,
            };
        }

        auto ref = args[0];
        if (!(ref instanceof hash<DataProviderFieldReference>)) {
            throw "WHERE-ERROR", sprintf("%s in a condition of an update or delete needs a field as its first "
                "argument; got type %y", DataProviderCondition::getOpName(exp.exp), ref.type());
        }
        string field = ref.field;
        list<string> path = ref.field_path ?? AbstractDataProvider::getFieldPath(field);
        *hash<string, AbstractDataField> fields = record_type;
        *AbstractDataProviderType type;
        foreach string key in (path) {
            if ($#) {
                hash<string, bool> codes = DataProviderCondition::getTypeCodes(type);
                if (!codes{NT_HASH} && !codes{NT_ALL}) {
                    throw "WHERE-ERROR", sprintf("field %y: there is no %y in a field of type %y", field, key,
                        type.getName());
                }
            }
            if (fields && !fields{key}) {
                throw "WHERE-ERROR", sprintf("field %y is not a field of the record and cannot be used in a condition; "
                    "known fields: %y", field, keys fields);
            }
            type = fields ? fields{key}.getType() : NOTHING;
            fields = type ? type.getFields() : NOTHING;
        }

        args = args[1..];
        foreach auto arg in (args) {
            if (DataProviderCondition::isTypedExpression(arg) || (arg.typeCode() == NT_HASH && arg.hasKey("exp"))) {
                throw "WHERE-ERROR", sprintf("field %y: %s in a condition of an update or delete compares a field with "
                    "values only", field, DataProviderCondition::getOpName(exp.exp));
            }
        }
        if (ExpressionOps{op}) {
            return DataProviderCondition::getExpressionOnlyTerm(field, path, op, args, type, search);
        }
        auto arg;
        switch (op) {
            case DP_SEARCH_OP_BETWEEN:
                arg = args;
                break;
            case DP_SEARCH_OP_IN:
                # "in" is given with one list, or with the values as separate arguments
                arg = args.size() == 1 && args[0].typeCode() == NT_LIST ? args[0] : args;
                break;
            case DP_SEARCH_OP_REGEX:
                # "regex" / "regex-match" takes a pattern and optional options
                arg = args.size() == 1 ? args[0] : args;
                break;
            default:
                if (args.size() != 1) {
                    throw "WHERE-ERROR", sprintf("field %y: %s needs one value; got %d", field,
                        DataProviderCondition::getOpName(exp.exp), args.size());
                }
                arg = args[0];
                break;
        }
        return DataProviderCondition::getComparisonTerm(field, path, op, arg, type, search);
    }

    #! Returns the term for an operator that only an expression can have
    private static hash<DataProviderConditionTerm> getExpressionOnlyTerm(string field, list<string> path, string op,
            list<auto> args, *AbstractDataProviderType type, bool search) {
        switch (op) {
            case DP_OP_NOT_IN: {
                if (!args) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y needs a list of values", field, op);
                }
                # as with "in", one list or the values as separate arguments
                return <DataProviderConditionTerm>{
                    "op": DP_SEARCH_OP_NOT,
                    "field": field,
                    "parts": (DataProviderCondition::getComparisonTerm(field, path, DP_SEARCH_OP_IN,
                        args.size() == 1 && args[0].typeCode() == NT_LIST ? args[0] : args, type, search),),
                };
            }
            case DP_OP_IS_NULL:
            case DP_OP_IS_NOT_NULL:
                if (args) {
                    throw "WHERE-ERROR", sprintf("field %y: operator %y takes no value; got %d", field, op,
                        args.size());
                }
                return DataProviderCondition::getComparisonTerm(field, path,
                    op == DP_OP_IS_NULL ? DP_SEARCH_OP_EQ : DP_SEARCH_OP_NE, NOTHING, type, search);
        }

        if (!args || args.size() > 2) {
            throw "WHERE-ERROR", sprintf("field %y: operator %y needs a text and an optional option; got %d values",
                field, op, args.size());
        }
        DataProviderCondition::checkTextField(field, op, type);
        auto text = args[0];
        if (DataProviderCondition::isNumeric(text)) {
            text = DataProviderCondition::getNumericText(text);
        }
        if (text.typeCode() != NT_STRING || !text.isEncodingValid()) {
            throw "WHERE-ERROR", sprintf("field %y: operator %y needs a valid text; got type %y", field, op,
                args[0].type());
        }
        auto option = args[1];
        if (DataProviderCondition::isUnset(option)) {
            option = False;
        }
        if (option.typeCode() != NT_BOOLEAN && (op == DP_OP_LIKE || option.typeCode() != NT_HASH)) {
            throw "WHERE-ERROR", sprintf("field %y: the option of operator %y must be %s; got type %y", field, op,
                op == DP_OP_LIKE ? "a boolean value" : "a boolean value or a hash with a locale", option.type());
        }
        if (op == DP_OP_LIKE) {
            return DataProviderCondition::getComparisonTerm(field, path, DP_SEARCH_OP_REGEX,
                (dp_get_like_regex(text), DpLikeRegexOptions | (option ? RE_Caseless : 0)), type, search);
        }
        if (!text.val() && !search) {
            throw "WHERE-ERROR", sprintf("field %y: operator %y needs a text that is not empty", field, op);
        }
        hash<DataProviderConditionTerm> rv = <DataProviderConditionTerm>{
            "op": op,
            "field": field,
            "path": path,
            "value_types": type ? type.getDirectTypeHash() : NOTHING,
        };
        if (option.typeCode() == NT_BOOLEAN) {
            rv.ignore_case = option;
            rv.arg = option ? text.upr() : text;
            return rv;
        }
        try {
            rv.locale_options = dp_get_string_predicate_locale_options(option, op);
            # wrong options are found here, and not when the first record is compared
            dp_eval_locale_string_predicate("", op, text, rv.locale_options);
        } catch (hash<ExceptionInfo> ex) {
            throw dp_raise_unchanged(ex.err) ? ex.err : "WHERE-ERROR", sprintf("field %y: operator %y has "
                "locale options that cannot be used: %s", field, op, ex.err);
        }
        rv.arg = text;
        return rv;
    }

    #! Checks that a field can have text
    private static checkTextField(string field, string op, *AbstractDataProviderType type) {
        hash<string, bool> codes = DataProviderCondition::getTypeCodes(type);
        if (!codes{NT_STRING} && !codes{NT_ALL}) {
            throw "WHERE-ERROR", sprintf("field %y of type %y is not text and cannot be used with operator %y",
                field, type.getName(), op);
        }
    }

    #! Checks a value that is compared for its order
    private static auto checkOrderValue(string field, string op, auto val, *AbstractDataProviderType type) {
        auto rv = DataProviderCondition::checkValue(field, op, val, type);
        switch (rv.typeCode()) {
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_DATE:
                return rv;
            case NT_STRING:
                if (rv.val()) {
                    return rv;
                }
                break;
        }
        throw "WHERE-ERROR", sprintf("field %y: operator %y cannot compare the order of a value of type %y%s", field,
            op, val.type(), val === "" ? " that is empty" : "");
    }

    #! Returns the text of a string or a number; the text of a number has all its digits
    private static string getNumericText(auto val) {
        switch (val.typeCode()) {
            case NT_FLOAT:
                return DataProvider::getFloatText(val);
            case NT_NUMBER:
                return DataProvider::getExactNumberText(val);
        }
        return val.toString();
    }

    #! Checks a value that is not a hash against the type of the field and returns it in the type to compare
    private static auto checkValue(string field, string op, auto val, *AbstractDataProviderType type) {
        if (DataProviderCondition::isUnset(val)) {
            return;
        }
        hash<string, bool> codes = DataProviderCondition::getTypeCodes(type);
        bool any = codes{NT_ALL} ?? False;
        bool numeric = codes{NT_INT} || codes{NT_FLOAT} || codes{NT_NUMBER};
        if (numeric && DataProvider::isOutsideFloatRange(val)) {
            throw "WHERE-ERROR", sprintf("field %y cannot be compared with a number that is outside the range of a "
                "float with operator %y", field, op);
        }
        switch (val.typeCode()) {
            case NT_STRING:
                if (any || codes{NT_STRING}) {
                    return val;
                }
                if (numeric && dp_is_decimal_text(val)) {
                    return number(val);
                }
                if (codes{NT_DATE} && exists (*date d = dp_get_iso_date(val))) {
                    return d;
                }
                if (codes{NT_BOOLEAN} && (val == "true" || val == "false")) {
                    return val == "true";
                }
                break;
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                # a value that is not equal to itself (NaN) has no order and equals nothing
                if (val != val) {
                    break;
                }
                if (any || numeric) {
                    return val;
                }
                # a text field that accepts numbers holds them as text, which is compared with a number as a number
                if (codes{NT_STRING} && type.getAcceptTypeHash(){val.type()}) {
                    return val;
                }
                break;
            case NT_LIST:
                if (any || codes{NT_LIST}) {
                    return DataProviderCondition::checkList(field, op, val, type);
                }
                break;
            case NT_BOOLEAN:
            case NT_DATE:
            case NT_BINARY:
                if (any || codes{val.typeCode()} || (val.typeCode() == NT_BINARY && type.getAcceptTypeHash().binary)) {
                    return val;
                }
                break;
        }
        throw "WHERE-ERROR", sprintf("field %y%s cannot be compared with this value of type %y with operator %y", field,
            type ? sprintf(" of type %y", type.getName()) : "", val.type(), op);
    }

    #! Checks a list that is compared as a whole and returns it with its elements in the types to compare
    private static list<auto> checkList(string field, string op, list<auto> val, *AbstractDataProviderType type) {
        *AbstractDataProviderType elem_type = type ? type.getElementType() : NOTHING;
        list<auto!> rv = ();
        foreach auto elem in (val) {
            push rv, DataProviderCondition::checkElement(field, op, elem, elem_type);
        }
        return rv;
    }

    #! Checks a value inside a list and returns it in the type to compare
    /** The elements are data, so an operator, an expression or an unknown key in them is refused
    */
    private static auto checkElement(string field, string op, auto val, *AbstractDataProviderType type) {
        if (val.typeCode() != NT_HASH) {
            auto rv = DataProviderCondition::checkValue(field, op, val, type);
            if (DataProviderCondition::isNumeric(rv)) {
                hash<string, bool> codes = DataProviderCondition::getTypeCodes(type);
                # an element of a list is the same only with the same type, and a text field holds text
                if (codes{NT_STRING} && !codes{NT_INT} && !codes{NT_FLOAT} && !codes{NT_NUMBER} && !codes{NT_ALL}) {
                    return DataProviderCondition::getNumericText(rv);
                }
            }
            return rv;
        }
        DataProviderCondition::checkHash(field, val, type);
        *hash<string, AbstractDataField> fields = type ? type.getFields() : NOTHING;
        hash<auto!> rv = {};
        foreach hash<auto> i in (val.pairIterator()) {
            string name = field + "." + i.key;
            rv{i.key} = DataProviderCondition::checkElement(name, op, i.value,
                DataProviderCondition::getField(name, i.key, fields));
        }
        return rv;
    }

    #! Returns the type of an operator's argument, with the types of the elements of a list, for error messages
    private static string getArgType(auto arg) {
        return arg.typeCode() == NT_LIST
            ? sprintf("a list with the types %y", (map $1.type(), arg))
            : sprintf("type %y", arg.type());
    }

    #! Returns @ref True if the value is @ref nothing or @ref null
    private static bool isUnset(auto val) {
        return !exists val || val === NULL;
    }

    #! Returns the value of the field in the record
    private static auto getRecordValue(hash<auto> record, hash<DataProviderConditionTerm> term) {
        auto rv = record;
        foreach string key in (term.path) {
            if (DataProviderCondition::isUnset(rv)) {
                return;
            }
            if (rv.typeCode() != NT_HASH) {
                throw "WHERE-ERROR", sprintf("field %y cannot be compared: the record has a value of type %y where the "
                    "condition has a hash", term.field, rv.type());
            }
            rv = rv{key};
        }
        return rv;
    }

    #! Returns a value of a record as the text that is compared
    private static string getRecordText(string field, auto val) {
        switch (val.typeCode()) {
            case NT_STRING:
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER: {
                string text = DataProviderCondition::getNumericText(val);
                if (!text.isEncodingValid()) {
                    throw "WHERE-ERROR", sprintf("field %y: the record has text with an invalid encoding", field);
                }
                return text;
            }
        }
        throw "WHERE-ERROR", sprintf("field %y: the record has a value of type %y, which is not text", field,
            val.type());
    }

    #! Returns if a text starts with, ends with or contains the text of a term
    private static bool evalTextTerm(hash<DataProviderConditionTerm> term, string text) {
        if (term.locale_options) {
            return dp_eval_locale_string_predicate(text, term.op, term.arg, term.locale_options);
        }
        if (term.ignore_case) {
            text = text.upr();
        }
        switch (term.op) {
            case DP_OP_STARTS_WITH:
                return text.startsWith(term.arg);
            case DP_OP_ENDS_WITH:
                return text.endsWith(term.arg);
        }
        return text.contains(term.arg);
    }

    #! Evaluates a term; returns @ref nothing "NOTHING" if a missing value makes the result unknown
    private static *bool evalTerm(hash<auto> record, hash<DataProviderConditionTerm> term) {
        switch (term.op) {
            case DP_SEARCH_OP_EQ:
                return DataProviderCondition::evalEqual(record, term);
            case DP_SEARCH_OP_NE:
                return dp_not3(DataProviderCondition::evalEqual(record, term));
            case DP_SEARCH_OP_NOT: {
                return dp_not3(DataProviderCondition::evalTerm(record, term.parts[0]));
            }
            case DP_OP_AND: {
                bool has_unknown = False;
                foreach hash<DataProviderConditionTerm> part in (term.parts) {
                    *bool v = DataProviderCondition::evalTerm(record, part);
                    if (!exists v) {
                        has_unknown = True;
                    } else if (!v) {
                        return False;
                    }
                }
                return has_unknown ? NOTHING : True;
            }
            case DP_OP_OR: {
                bool has_unknown = False;
                foreach hash<DataProviderConditionTerm> part in (term.parts) {
                    *bool v = DataProviderCondition::evalTerm(record, part);
                    if (!exists v) {
                        has_unknown = True;
                    } else if (v) {
                        return True;
                    }
                }
                return has_unknown ? NOTHING : False;
            }
        }

        auto val = DataProviderCondition::getRecordValue(record, term);
        if (DataProviderCondition::isUnset(val)) {
            # nothing is in an empty list
            return term.op == DP_SEARCH_OP_IN && !term.arg ? False : NOTHING;
        }
        switch (term.op) {
            case DP_SEARCH_OP_BETWEEN:
                return DataProviderCondition::isInOrder(DP_SEARCH_OP_GE, term.field, val, term.arg[0], term.given[0])
                    && DataProviderCondition::isInOrder(DP_SEARCH_OP_LE, term.field, val, term.arg[1], term.given[1]);
            case DP_SEARCH_OP_IN:
                return DataProviderCondition::isAnyEqual(term, val, term.arg);
            case DP_SEARCH_OP_REGEX:
                return regex(DataProviderCondition::getRecordText(term.field, val), term.arg, term.regex_options);
            case DP_OP_STARTS_WITH:
            case DP_OP_ENDS_WITH:
            case DP_OP_CONTAINS:
                return DataProviderCondition::evalTextTerm(term,
                    DataProviderCondition::getRecordText(term.field, val));
        }
        @assert(OrderOps{term.op}, "unexpected operator");
        return DataProviderCondition::isInOrder(term.op, term.field, val, term.arg, term.given);
    }

    #! Returns if the value of a record equals the value of a term, or @ref nothing "NOTHING" if that is unknown
    /** "No value" in the condition asks if the record has no value */
    private static *bool evalEqual(hash<auto> record, hash<DataProviderConditionTerm> term) {
        auto val = DataProviderCondition::getRecordValue(record, term);
        if (DataProviderCondition::isUnset(val) && !DataProviderCondition::isUnset(term.arg)) {
            return;
        }
        return DataProviderCondition::isAnyEqual(term, val, (term.arg,));
    }

    #! Returns @ref True if a value of a record equals one of the checked values of a condition
    /** If it equals none, and cannot be compared with one of them, the condition is refused: "not equal" would fit
        such a record, and "equal" would not, although neither is known
    */
    private static bool isAnyEqual(hash<DataProviderConditionTerm> term, auto val, list<auto> args) {
        *string wrong;
        foreach auto arg in (args) {
            *bool equal = DataProviderCondition::isEqual(term, val, arg,
                term.op == DP_SEARCH_OP_IN ? term.given[$#] : term.given);
            if (equal) {
                return True;
            }
            if (!exists equal) {
                wrong = arg.type();
            }
        }
        if (wrong) {
            throw "WHERE-ERROR", sprintf("field %y: the record has a value of type %y that cannot be read as a value "
                "of the field and cannot be compared with a value of type %y", term.field, val.type(), wrong);
        }
        return False;
    }

    #! Returns if a value of a record equals a checked value of a condition; @ref nothing if they cannot be compared
    private static *bool isEqual(hash<DataProviderConditionTerm> term, auto val, auto arg, auto given) {
        if (DataProviderCondition::isUnset(val) || DataProviderCondition::isUnset(arg)) {
            return DataProviderCondition::isUnset(val) && DataProviderCondition::isUnset(arg);
        }
        if (val.typeCode() == NT_LIST && arg.typeCode() == NT_LIST) {
            return DataProviderCondition::isSame(term.field, val, arg);
        }
        *list<auto> pair = DataProviderCondition::getComparable(term.field, val, arg);
        if (pair) {
            return DataProviderCondition::checkSearch(DP_SEARCH_OP_EQ, term.field, val, arg, given, pair[0] == pair[1]);
        }
        if (DataProviderCondition::isDifferent(term, val, arg)) {
            return False;
        }
    }

    #! Returns @ref True if two values without a common type are different, and not only impossible to compare
    private static bool isDifferent(hash<DataProviderConditionTerm> term, auto val, auto arg) {
        # a boolean field can be stored as a number or as text, so any other value has no known meaning
        if (arg.typeCode() == NT_BOOLEAN) {
            return False;
        }
        # empty text is not a value that cannot be read, but no value
        if (val === "") {
            return True;
        }
        bool typed = term.value_types && !term.value_types{NT_ALL};
        if (typed && term.value_types{val.typeCode()}) {
            return True;
        }
        if (DataProviderCondition::isNumeric(arg) || arg.typeCode() == NT_DATE) {
            return False;
        }
        # a single value can be read as text; a field without a type can have any value
        return !typed || (arg.typeCode() == NT_STRING && val.typeCode() != NT_LIST && val.typeCode() != NT_HASH
            && val.typeCode() != NT_BINARY);
    }

    #! Returns @ref True if a value in a list of a record is the same as the one in the list of a condition
    /** Only numbers of different types, and a date and its text, are the same with different types
    */
    private static bool isSame(string field, auto val, auto arg) {
        if (DataProviderCondition::isUnset(val) || DataProviderCondition::isUnset(arg)) {
            return DataProviderCondition::isUnset(val) && DataProviderCondition::isUnset(arg);
        }
        if (val.typeCode() == NT_LIST && arg.typeCode() == NT_LIST) {
            if (val.size() != arg.size()) {
                return False;
            }
            foreach auto elem in (arg) {
                if (!DataProviderCondition::isSame(field, val[$#], elem)) {
                    return False;
                }
            }
            return True;
        }
        if (val.typeCode() == NT_HASH && arg.typeCode() == NT_HASH) {
            foreach string key in (keys (val + arg)) {
                if (!DataProviderCondition::isSame(field, val{key}, arg{key})) {
                    return False;
                }
            }
            return True;
        }
        if (val.typeCode() != arg.typeCode()
            && !(DataProviderCondition::isNumeric(val) && DataProviderCondition::isNumeric(arg))
            && !(val.typeCode() == NT_DATE && arg.typeCode() == NT_STRING)
            && !(val.typeCode() == NT_STRING && arg.typeCode() == NT_DATE)) {
            return False;
        }
        *list<auto> pair = DataProviderCondition::getComparable(field, val, arg);
        return pair ? pair[0] == pair[1] : False;
    }

    #! Returns @ref True if a value of a record has the given order to a checked value of a condition
    private static bool isInOrder(string op, string field, auto val, auto arg, auto given) {
        *list<auto> pair = DataProviderCondition::getComparable(field, val, arg);
        if (!pair) {
            throw "WHERE-ERROR", sprintf("field %y: the record's value of type %y has no order to a value of type %y",
                field, val.type(), arg.type());
        }
        bool result;
        switch (op) {
            case DP_SEARCH_OP_LT:
                result = pair[0] < pair[1];
                break;
            case DP_SEARCH_OP_LE:
                result = pair[0] <= pair[1];
                break;
            case DP_SEARCH_OP_GT:
                result = pair[0] > pair[1];
                break;
            default:
                result = pair[0] >= pair[1];
        }
        return DataProviderCondition::checkSearch(op, field, val, arg, given, result);
    }

    #! Returns the result of a comparison after checking that a search with the given value has the same one
    /** Only a float and a decimal number are checked, also one that is given as longer text or with an exponent: a
        search compares them by 15 digits.  An integer has an exact value in both.  Shorter text is not checked: it
        stands for the same number in a search and here (see dp_text_numbers()).
    */
    private static bool checkSearch(string op, string field, auto val, auto arg, auto given, bool result) {
        if (!((val.typeCode() == NT_FLOAT && (arg.typeCode() == NT_NUMBER || arg.typeCode() == NT_STRING))
            || (arg.typeCode() == NT_FLOAT && (val.typeCode() == NT_NUMBER || val.typeCode() == NT_STRING)))) {
            return result;
        }
        if ((val.typeCode() == NT_STRING && dp_cmp_text(val, given).typeCode() != NT_NUMBER)
            || (given.typeCode() == NT_STRING && dp_cmp_text(given, val).typeCode() != NT_NUMBER)) {
            return result;
        }
        bool search;
        switch (op) {
            case DP_SEARCH_OP_EQ:
                search = dp_eq(val, given);
                break;
            case DP_SEARCH_OP_LT:
                search = dp_lt(val, given);
                break;
            case DP_SEARCH_OP_LE:
                search = dp_le(val, given);
                break;
            case DP_SEARCH_OP_GT:
                search = dp_gt(val, given);
                break;
            default:
                search = dp_ge(val, given);
        }
        if (search != result) {
            throw "WHERE-ERROR", sprintf("field %y: a decimal number and a floating-point number that are equal only "
                "by rounding cannot be compared", field);
        }
        return result;
    }

    #! Returns two values as values that can be compared, or @ref nothing if they cannot be compared
    private static *list<auto> getComparable(string field, auto val, auto arg) {
        bool val_number = DataProviderCondition::isNumeric(val);
        bool arg_number = DataProviderCondition::isNumeric(arg);
        if (val_number && arg_number) {
            return DataProviderCondition::getComparableNumbers(field, val, arg);
        }
        if (val.typeCode() == NT_DATE && arg.typeCode() == NT_DATE) {
            return DataProviderCondition::getComparableDates(field, val, arg);
        }
        if (val.typeCode() == arg.typeCode()) {
            return (val, arg);
        }
        if (arg.typeCode() == NT_BOOLEAN) {
            # a boolean field can be stored as a number or as text
            if (val_number && (val == 0 || val == 1)) {
                return (val == 1, arg);
            }
            if (val.typeCode() == NT_STRING && (val == "true" || val == "false")) {
                return (val == "true", arg);
            }
            return;
        }
        if (val.typeCode() == NT_STRING) {
            # the text that a search reads as a number
            *hash<auto> numbers = arg_number ? dp_text_numbers(val) : NOTHING;
            if (numbers) {
                return DataProviderCondition::getComparableNumbers(field, numbers.exact, arg);
            }
            if (arg.typeCode() == NT_DATE && exists (*date d = dp_get_iso_date(val))) {
                return DataProviderCondition::getComparableDates(field, d, arg);
            }
            return;
        }
        if (arg.typeCode() == NT_STRING) {
            *hash<auto> numbers = val_number ? dp_text_numbers(arg) : NOTHING;
            if (numbers) {
                return DataProviderCondition::getComparableNumbers(field, val, numbers.exact);
            }
            if (val.typeCode() == NT_DATE && exists (*date d = dp_get_iso_date(arg))) {
                return DataProviderCondition::getComparableDates(field, val, d);
            }
        }
    }

    #! Returns two dates after checking that both are relative or both are absolute
    /** An absolute date is always greater than a relative one, so a comparison would fit all records or none
    */
    private static list<auto> getComparableDates(string field, date val, date arg) {
        if (val.relative() != arg.relative()) {
            throw "WHERE-ERROR", sprintf("field %y: a relative date cannot be compared with an absolute date", field);
        }
        return (val, arg);
    }

    #! Returns two numbers in a type that keeps their values
    /** A decimal number that is the nearest float only by rounding, and not by its digits, is refused: the record could
        have been read from that number or from another one
    */
    private static list<auto> getComparableNumbers(string field, auto val, auto arg) {
        if (val.typeCode() == arg.typeCode()) {
            return (val, arg);
        }
        # a decimal number is not exact as a float, so 0.1n is compared with the float 0.1 as a float; whole numbers,
        # and values where a float cannot hold each whole number, are compared exactly
        if ((val.typeCode() == NT_FLOAT && DataProviderCondition::isDecimal(arg))
            || (arg.typeCode() == NT_FLOAT && DataProviderCondition::isDecimal(val))) {
            if (float(val) == float(arg) && !dp_eq(val, arg)) {
                throw "WHERE-ERROR", sprintf("field %y: a number with more digits than a float has cannot be compared "
                    "with a float", field);
            }
            return (float(val), float(arg));
        }
        return (DataProviderCondition::getExactNumber(val), DataProviderCondition::getExactNumber(arg));
    }

    #! Returns the number of a value; the conversion of a whole float would lose digits
    private static number getExactNumber(auto val) {
        return number(val.typeCode() == NT_FLOAT && val - val == 0.0 ? DataProvider::getDecimalFloatText(val) : val);
    }

    #! Returns @ref True for an arbitrary-precision number with decimal places that a float can hold approximately
    private static bool isDecimal(auto val) {
        return val.typeCode() == NT_NUMBER && val.abs() < MaxExactFloat && val != floor(val);
    }

    #! Returns @ref True if the value is a number
    private static bool isNumeric(auto val) {
        return val.typeCode() == NT_INT || val.typeCode() == NT_FLOAT || val.typeCode() == NT_NUMBER;
    }
}

#! Text that is a decimal number
const DpNumberPattern = "^[+-]?([0-9]+(\\.[0-9]*)?|\\.[0-9]+)([eE][+-]?[0-9]+)?\\z";

#! Text that is an ISO-8601 date
const DpDatePattern = "^[0-9]{4}-[0-9]{2}-[0-9]{2}([T ][0-9]{2}:[0-9]{2}(:[0-9]{2}([.][0-9]+)?)?"
    "(Z|[+-][0-9]{2}:?[0-9]{2})?)?\\z";

#! Returns @ref True if the text is a decimal number
bool sub dp_is_decimal_text(string val) {
    return val.isEncodingValid() && regex(val, DpNumberPattern);
}

#! Returns the date for ISO-8601 text, or @ref nothing if the text is not a date
*date sub dp_get_iso_date(string val) {
    if (!val.isEncodingValid() || !regex(val, DpDatePattern)) {
        return;
    }
    try {
        return date(val);
    } catch (hash<ExceptionInfo> ex) {
        # the text has the form of a date but is not one, such as 2026-02-30
        return;
    }
}

#! The condition of a search that is compared with records whose values can be text in place of the field's type
/** For a data provider that compares the condition of a search itself, while the service sends numbers, dates or
    boolean values as text.  A comparison of a field with values reads such text as the type of the field, as
    @ref DataProviderCondition does for an update or a delete, so that a search finds each record that an update or a
    delete with the same condition changes.

    @par Example:
    @code{.py}
DataProviderSearchCondition cond(where_cond, getRecordTypeImpl());
list<hash<auto>> found = select records, cond.fits($1);
    @endcode

    @par Rules
    - the type of the field decides: a field that accepts text, or any value, is compared as in any other search
    - this applies to equality, order, \c between, \c inRange, \c in and \c notIn of a field of the record with values
      or template references, also in \c &&, \c || and \c !.  Any other operator, a comparison of two fields and a
      function get the value as the record has it
    - text is read as a number in a number field if the condition gives the number as text; with a number in the
      condition, each search compares text as the number that it stands for (see @ref dpql_number_float)
    - in a date field, ISO-8601 text is a date in the record and in the condition; text without a time zone is in the
      current time zone.  A value of the record that is not a date has no order to a date, so the comparison is unknown
    - in a boolean field, the text \c "true" and \c "false" and the numbers \c 1 and \c 0 are boolean values
    - text in a number field that is not a number has no order to a number, so the comparison is unknown
    - any other value that cannot be read as the type of the field is compared as it is, and raises no error; an update
      or a delete is refused then
    - a template reference that is compared with a number, date or boolean field is resolved by the constructor, and
      not for each record; one that gives a list or a hash for a single value is resolved for each record, too

    @since %DataProvider 3.79
*/
public final class DataProviderSearchCondition {
    private:internal {
        #! The condition; a comparison of a field that is read as its type has the key of the value that was read
        hash<auto> cond;

        #! The values to read from each record: the key they get, with "field", "kind" and "order"
        hash<auto!> readings = {};

        #! The fields of the record
        *hash<string, AbstractDataField> record_type;

        #! The context for template references
        *hash<auto> template_context;

        #! The template context with the numbers of the texts in the condition, which are converted once
        *hash<auto> match_context;

        #! Operators that compare equality
        const EqualityOps = {
            DP_SEARCH_OP_EQ: True,
            DP_SEARCH_OP_NE: True,
            DP_SEARCH_OP_IN: True,
            DP_OP_NOT_IN: True,
        };

        #! Operators that compare the order of values
        const OrderOps = {
            DP_SEARCH_OP_LT: True,
            DP_SEARCH_OP_LE: True,
            DP_SEARCH_OP_GT: True,
            DP_SEARCH_OP_GE: True,
            DP_SEARCH_OP_BETWEEN: True,
            DP_OP_RANGE: True,
        };
    }

    #! Creates the object from the condition of a search
    /** @param where_cond the condition: a hash of field names and values, where a value can be an operator made with a
        \c dp_op_*() function, or a @ref DataProviderExpression
        @param record_type the fields of the record; without them, no value is read as another type
        @param template_context optional context for the resolution of template references

        @throw WHERE-ERROR an operator is not known or has no argument
        @throw DATA-PROVIDER-EXPRESSION-ERROR an expression is unknown or has a wrong number of arguments
    */
    constructor(hash<auto> where_cond, *hash<string, AbstractDataField> record_type,
            *hash<auto> template_context) {
        self.record_type = record_type;
        self.template_context = template_context;
        if (where_cond instanceof hash<DataProviderExpression>) {
            cond = readExpression(AbstractDataProvider::prepareExpression(
                cast<hash<DataProviderExpression>>(where_cond)));
        } else {
            AbstractDataProviderRecordIterator::checkGenericWhere(where_cond, record_type);
            hash<auto!> rv = {};
            foreach hash<auto> i in (where_cond.pairIterator()) {
                *hash<auto> comparison = readFieldCondition(i.key, i.value);
                if (comparison) {
                    rv{comparison.key} = comparison.value;
                } else {
                    rv{i.key} = i.value;
                }
            }
            cond = rv;
        }
        match_context = dp_add_text_numbers(template_context, cond);
    }

    #! Returns @ref True if the record fits the condition
    /** @param record the record as the service sent it; it is not changed

        @return @ref True if the condition is true; @ref False if it is false or unknown
    */
    bool fits(hash<auto> record) {
        if (readings) {
            hash<auto!> values = record;
            foreach hash<auto> i in (readings.pairIterator()) {
                auto value = record{i.value.field};
                # a missing value stays missing
                if (!dp_is_missing(value)) {
                    values{i.key} = DataProviderSearchCondition::readRecordValue(i.value.kind, i.value.order, value);
                }
            }
            record = values;
        }
        return cond instanceof hash<DataProviderExpression>
            ? AbstractDataProviderRecordIterator::matchGeneric(record, cast<hash<DataProviderExpression>>(cond),
                match_context)
            : AbstractDataProviderRecordIterator::matchGeneric(record, cond, match_context, record_type);
    }

    #! Returns the condition of one field with its values read as the field's type, or @ref nothing to leave it as it is
    /** @return a hash with the \c key of the value in the record and the \c value of the condition
    */
    private:internal *hash<auto> readFieldCondition(string field, auto value) {
        *string kind = getKind(field);
        if (!kind) {
            return;
        }
        # the operators around the comparison: only "not" has another operator as its argument
        list<string> outer = ();
        string op = DP_SEARCH_OP_EQ;
        auto arg = value;
        if (value.typeCode() == NT_HASH && !AbstractDataProviderRecordIterator::isTemplateReferenceValue(value)) {
            while (True) {
                if (arg.typeCode() != NT_HASH || arg.op.typeCode() != NT_STRING || !arg.hasKey("arg")) {
                    return;
                }
                op = OperatorAliasMap{arg.op} ?? arg.op;
                arg = arg.arg;
                if (op != DP_SEARCH_OP_NOT) {
                    break;
                }
                push outer, op;
            }
            if (!EqualityOps{op} && !OrderOps{op}) {
                return;
            }
        }
        bool is_list = op == DP_SEARCH_OP_IN || op == DP_SEARCH_OP_BETWEEN;
        if (is_list) {
            arg = resolveReference(arg);
        }
        if (is_list && arg.typeCode() != NT_LIST) {
            return;
        }
        *hash<auto> comparison = readComparison(kind, field, op, is_list ? arg : (arg,));
        if (!comparison) {
            return;
        }
        auto rv = is_list ? comparison.args : comparison.args[0];
        if (value.typeCode() == NT_HASH && !AbstractDataProviderRecordIterator::isTemplateReferenceValue(value)) {
            rv = {"op": op, "arg": rv};
            foreach string name in (outer) {
                rv = {"op": name, "arg": rv};
            }
        }
        return {"key": comparison.key, "value": rv};
    }

    #! Returns an expression in which the values that are compared with a field are read as the field's type
    private:internal hash<DataProviderExpression> readExpression(hash<DataProviderExpression> exp) {
        string op = OperatorAliasMap{exp.exp} ?? exp.exp;
        if (op == DP_OP_AND || op == DP_OP_OR || op == DP_SEARCH_OP_NOT) {
            exp.args = map $1 instanceof hash<DataProviderExpression>
                ? readExpression(cast<hash<DataProviderExpression>>($1))
                : $1, exp.args;
            return exp;
        }
        if (!EqualityOps{op} && !OrderOps{op}) {
            return exp;
        }
        # one argument is a field of the record, and the others are values
        *int pos;
        foreach auto arg in (exp.args) {
            if (arg instanceof hash<DataProviderFieldReference>) {
                if (exists pos) {
                    return exp;
                }
                pos = $#;
            }
        }
        if (!exists pos) {
            return exp;
        }
        list<string> path = exp.args[pos].field_path ?? AbstractDataProvider::getFieldPath(exp.args[pos].field);
        *string kind = path.size() == 1 ? getKind(path[0]) : NOTHING;
        if (!kind) {
            return exp;
        }
        list<auto!> values = ();
        foreach auto arg in (exp.args) {
            if ($# != pos) {
                push values, arg;
            }
        }
        # "in" and "notIn" are given with one list, or with the values as separate arguments
        bool is_list = False;
        if (values.size() == 1 && (op == DP_SEARCH_OP_IN || op == DP_OP_NOT_IN)) {
            values[0] = resolveReference(values[0]);
            is_list = values[0].typeCode() == NT_LIST;
        }
        *hash<auto> comparison = readComparison(kind, path[0], op, is_list ? values[0] : values);
        if (!comparison) {
            return exp;
        }
        list<auto> read = is_list ? (comparison.args,) : comparison.args;
        list<auto!> args = ();
        foreach auto arg in (exp.args) {
            if ($# == pos) {
                push args, <DataProviderFieldReference>{
                    "field": AbstractDataProvider::escapeFieldPathKey(comparison.key),
                    "field_path": (comparison.key,),
                };
            } else {
                push args, read[$# > pos ? $# - 1 : $#];
            }
        }
        exp.args = args;
        return exp;
    }

    #! Returns the values of a comparison with a field, read as its type, or @ref nothing if none of them is
    /** @return a hash with the \c key that the value of the record gets, and the values as \c args
    */
    private:internal *hash<auto> readComparison(string kind, string field, string op, list<auto> args) {
        bool order = OrderOps{op} ?? False;
        # a boolean value has no order
        if (order && kind == "bool") {
            return;
        }
        list<auto!> rv = ();
        # the numbers of values that need a reading of the record's value, and of those that are not of the type
        int needed = 0;
        int other = 0;
        # the numbers that are given as such
        int numbers = 0;
        foreach auto arg in (args) {
            arg = resolveReference(arg);
            # only single values are compared here
            if (arg.typeCode() == NT_LIST || arg.typeCode() == NT_HASH) {
                return;
            }
            if (dp_is_missing(arg)) {
                push rv, arg;
                continue;
            }
            auto value = DataProviderSearchCondition::readConditionValue(kind, arg);
            if (exists value) {
                # any search compares text in the record with a number as a number
                if (kind != "number" || value.typeCode() == NT_STRING) {
                    ++needed;
                } else {
                    ++numbers;
                }
                push rv, value;
            } else {
                ++other;
                push rv, arg;
            }
        }
        # a value that is not of the type has no order to one that is
        if (order && other) {
            return;
        }
        if (!needed) {
            if (!order || !numbers) {
                return;
            }
            # each search compares the text of a number with these numbers; only other text must be left out
            kind = "number or nothing";
        }
        string key = sprintf("%s (read as %s%s)", field, kind, order ? ", ordered" : "");
        # the value that was read must not replace the value of another field
        while (record_type{key}) {
            key += "*";
        }
        readings{key} = {"field": field, "kind": kind, "order": order};
        return {"key": key, "args": rv};
    }

    #! Returns the value of a template reference; any other value unchanged
    private:internal auto resolveReference(auto value) {
        return AbstractDataProviderRecordIterator::isTemplateReferenceValue(value)
            ? AbstractDataProvider::evalGenericExpressionValue({}, cast<hash<DataProviderTemplateReference>>(value),
                template_context)
            : value;
    }

    #! Returns the type that text in a field is read as, or @ref nothing if the field accepts text or is not known
    private:internal *string getKind(string field) {
        *AbstractDataField f = record_type{field};
        *hash<string, bool> codes = f ? f.getType().getValueTypeCodes() : NOTHING;
        if (!codes || codes{NT_ALL} || codes{NT_STRING}) {
            return;
        }
        if (codes{NT_INT} || codes{NT_FLOAT} || codes{NT_NUMBER}) {
            return "number";
        }
        return codes{NT_DATE} ? "date" : (codes{NT_BOOLEAN} ? "bool" : NOTHING);
    }

    #! Returns a value of the condition as the type of the field, or @ref nothing if it is not a value of the type
    /** The text of a number stays text: it is compared with a float in the record in the way of each search
    */
    private:internal static auto readConditionValue(string kind, auto value) {
        switch (kind) {
            case "number":
                switch (value.typeCode()) {
                    case NT_INT:
                    case NT_FLOAT:
                    case NT_NUMBER:
                        return value;
                    case NT_STRING:
                        return dp_is_decimal_text(value) ? value : NOTHING;
                }
                return;
            case "date":
                if (value.typeCode() == NT_STRING) {
                    return dp_get_iso_date(value);
                }
                # a relative date has no order to an absolute one
                return value.typeCode() == NT_DATE && !value.relative() ? value : NOTHING;
        }
        if (value.typeCode() == NT_STRING && (value == "true" || value == "false")) {
            return value == "true";
        }
        return value.typeCode() == NT_BOOLEAN ? value : NOTHING;
    }

    #! Returns @ref True if the text is not a number
    /** Text with an invalid encoding, which a comparison refuses, and a number outside of the range of a number, which
        has an order, are not other text.
    */
    private:internal static bool isOtherText(string value) {
        return value.isEncodingValid() && !dp_text_numbers(value)
            && (dp_is_short_text(value) || !DataProvider::isNumberText(value));
    }

    #! Returns a value of a record as the type of the field; a value that cannot be read is returned as it is
    /** @return the value; @ref nothing if the order of a value to a date is compared, and it is not a date, or that of
        text to a number, and the text is not a number
    */
    private:internal static auto readRecordValue(string kind, bool order, auto value) {
        switch (kind) {
            case "number":
                if (value.typeCode() != NT_STRING) {
                    return value;
                }
                return dp_text_numbers(value).exact
                    ?? (order && DataProviderSearchCondition::isOtherText(value) ? NOTHING : value);
            case "number or nothing":
                return value.typeCode() == NT_STRING && DataProviderSearchCondition::isOtherText(value)
                    ? NOTHING
                    : value;
            case "date": {
                *date d;
                if (value.typeCode() == NT_DATE) {
                    d = value;
                } else if (value.typeCode() == NT_STRING) {
                    d = dp_get_iso_date(value);
                }
                return d ?? (order ? NOTHING : value);
            }
        }
        switch (value.typeCode()) {
            case NT_STRING:
                return value == "true" ? True : (value == "false" ? False : value);
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                return value == 1 ? True : (value == 0 ? False : value);
        }
        return value;
    }
}
}
