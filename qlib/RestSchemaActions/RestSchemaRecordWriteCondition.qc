# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore RestSchemaActions module definition

/*  RestSchemaRecordWriteCondition.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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
# private class
# compares the records found for an update or a delete with the condition before anything is written
#
# A search finds the records with the filters of the API and with the rules for searches.  For an update or a delete,
# each of the conditions joined with "and" is compared again with the rules of DataProviderCondition, also those that
# the API evaluated; a comparison with the value first is turned round for it.  A comparison of a field with another
# field or with a calculation, and a boolean field alone, cannot be prepared there.  RestSchemaRecordMatcher compares
# them, with the rules for an update or a delete; if an operand of such a comparison has no value, the result is
# unknown, also when it is negated.  The results of the parts of an "or" or a "not" are joined here.  A record must
# also have fitted the condition in the search
class RestSchemaRecordWriteCondition {
    private:internal {
        # the comparisons, with the one that has its operands exchanged
        const Turned = {
            DP_SEARCH_OP_EQ: DP_SEARCH_OP_EQ,
            DP_SEARCH_OP_NE: DP_SEARCH_OP_NE,
            DP_SEARCH_OP_LT: DP_SEARCH_OP_GT,
            DP_SEARCH_OP_LE: DP_SEARCH_OP_GE,
            DP_SEARCH_OP_GT: DP_SEARCH_OP_LT,
            DP_SEARCH_OP_GE: DP_SEARCH_OP_LE,
        };

        # the logical operators
        const Logical = {
            DP_OP_AND: True,
            DP_OP_OR: True,
            DP_SEARCH_OP_NOT: True,
        };

        # the operators that stand for their argument
        const ArgumentOps = {
            DP_EXPR_VALUE: True,
            DP_EXPR_TEMPLATE: True,
        };

        # the operators and functions that have a result for an operand without a value: the ones that ask for it, and
        # the ones that pass over it
        const MissingOps = {
            DP_FUNC_CONCAT: True,
            DP_FUNC_GREATEST: True,
            DP_FUNC_LEAST: True,
            DP_FUNC_FORMAT: True,
            DP_FUNC_COALESCE: True,
            DP_FUNC_NULLIF: True,
            DP_FUNC_IS_BLANK: True,
            DP_FUNC_IS_TYPE: True,
            DP_OP_IS_NULL: True,
            DP_OP_IS_NOT_NULL: True,
            DP_OP_HAS_VALUE: True,
            DP_OP_EXISTS: True,
            DP_OP_TERNARY: True,
        };

        # the conditions; a record fits if all of them fit
        list<hash<auto>> conditions = ();

        # the fields of the records
        *hash<string, AbstractDataField> record_type;

        # how the values of fields are read for the comparison
        *hash<string, hash<RestSchemaRecordComparisonInfo>> comparisons;
    }

    # raises WHERE-ERROR if the condition cannot be evaluated
    #
    # @param conjuncts the conditions joined with "and"
    # @param table the table
    # @param record_type the fields of the records
    # @param template_context the context for template references
    constructor(list<auto> conjuncts, hash<RestSchemaRecordTableInfo> table,
            *hash<string, AbstractDataField> record_type, *hash<auto> template_context) {
        # the types of the records as they are, for the parts that are compared as in the search
        self.record_type = record_type;
        comparisons = table.comparisons;
        foreach hash<auto> i in (comparisons.pairIterator()) {
            if (i.value.type.val() && record_type{i.key}) {
                record_type{i.key} = new QoreDataField(i.key, record_type{i.key}.getDescription(),
                    AbstractDataProviderType::get(i.value.type));
            }
        }
        hash<string, hash<RestSchemaRecordFilterInfo>> rules = {};
        map rules{RestSchemaRecordFilter::ruleKey($1.field, $1.operator)} = $1, table.filters, $1.exact;
        foreach auto arg in (conjuncts) {
            if (!(arg instanceof hash<DataProviderExpression>)) {
                auto value = RestSchemaRecordWriteCondition::resolveValue(arg, template_context);
                RestSchemaRecordWriteCondition::checkLists(value);
                push conditions, getNode(value, record_type);
                continue;
            }
            hash<DataProviderExpression> exp = RestSchemaRecordWriteCondition::turn(
                RestSchemaRecordWriteCondition::resolve(cast<hash<DataProviderExpression>>(arg), template_context));
            # once more, as the value of a template reference can be a list
            RestSchemaRecordWriteCondition::checkLists(exp);
            RestSchemaRecordWriteCondition::checkWords(exp, table);
            if (RestSchemaRecordWriteCondition::isValueComparison(exp)
                && exp.args[0] instanceof hash<DataProviderFieldReference>) {
                exp = RestSchemaRecordWriteCondition::applyRule(exp, rules);
            }
            push conditions, getNode(exp, record_type);
        }
    }

    # raises INVALID-OPERATION if a list is written as a condition: as an operand of a logical operator, by any of its
    # names and at any depth, or as the whole condition; also in an operator that stands for its argument
    #
    # @param arg a part of the condition
    # @param condition if this part is itself a condition, and not an operand of a comparison or of a function
    static checkLists(auto arg, bool condition = True) {
        if (arg.typeCode() == NT_LIST) {
            if (condition) {
                throw "INVALID-OPERATION", "a list cannot be evaluated as a condition; combine its elements with "
                    "\"&&\" or \"||\"";
            }
            foreach auto elem in (arg) {
                RestSchemaRecordWriteCondition::checkLists(elem, False);
            }
            return;
        }
        if (!(arg instanceof hash<DataProviderExpression>)) {
            return;
        }
        string op = OperatorAliasMap{arg.exp} ?? arg.exp;
        # a condition that is given as a value stays a condition
        bool conditions = Logical{op} || (condition && RestSchemaRecordWriteCondition::standsForArgument(op));
        foreach auto elem in (arg.args) {
            RestSchemaRecordWriteCondition::checkLists(elem, conditions);
        }
    }

    # returns True for "value" and "template", also if an application has registered the definition of one of them under
    # another name; it takes one argument
    private:internal static bool standsForArgument(string op) {
        if (ArgumentOps{op}) {
            return True;
        }
        *hash<DataProviderExpressionInfo> info = ExpressionTypes::getExpressionInfo(op);
        return info && ArgumentOps{info.name} && info.args.size() == 1;
    }

    # returns True if a logical operator, by any of its names and at any depth, has no operands
    static bool hasEmptyOperator(auto arg) {
        bool exp = arg instanceof hash<DataProviderExpression>;
        if (exp && !arg.args && Logical{OperatorAliasMap{arg.exp} ?? arg.exp}) {
            return True;
        }
        foreach auto elem in (exp ? arg.args : (arg.typeCode() == NT_LIST ? arg : NOTHING)) {
            if (RestSchemaRecordWriteCondition::hasEmptyOperator(elem)) {
                return True;
            }
        }
        return False;
    }

    # returns True if the record fits the condition
    #
    # raises WHERE-ERROR if the record has a value that cannot be compared with the condition
    bool fits(hash<auto> record) {
        # a record whose values are all of one type could not hold a value of another type
        hash<auto!> rec = {};
        rec += record;
        foreach hash<auto> i in (comparisons.pairIterator()) {
            if (i.value.to_value && exists rec{i.key} && rec{i.key} !== NULL) {
                rec{i.key} = i.value.to_value(rec{i.key});
            }
        }
        foreach hash<auto> node in (conditions) {
            if (!eval(node, record, rec)) {
                return False;
            }
        }
        return True;
    }

    # returns a part of the condition as it is evaluated: "parts" for a logical operator, "fits" and "fits_not" for a
    # comparison of fields with values and its negation, or "matcher" for any other part
    private:internal hash<auto> getNode(auto arg, *hash<string, AbstractDataField> types) {
        if (RestSchemaRecordWriteCondition::isValueComparison(arg)) {
            hash<DataProviderExpression> exp = convert(cast<hash<DataProviderExpression>>(arg), types);
            return {
                "fits": DataProviderCondition::prepare(exp, types),
                "fits_not": DataProviderCondition::prepare(<DataProviderExpression>{
                    "exp": DP_SEARCH_OP_NOT,
                    "args": (exp,),
                }, types),
            };
        }
        if (!(arg instanceof hash<DataProviderExpression>)) {
            # a boolean field or a value as a condition
            return {
                "matcher": new RestSchemaRecordMatcher(<DataProviderExpression>{"exp": DP_OP_AND, "args": (arg,)},
                    record_type, True),
            };
        }
        string op = OperatorAliasMap{arg.exp} ?? arg.exp;
        if (Logical{op}) {
            list<auto!> parts = ();
            foreach auto part in (arg.args) {
                push parts, getNode(part, types);
            }
            return {"op": op, "parts": parts};
        }
        return {
            "op": op,
            "exp": arg,
            "matcher": new RestSchemaRecordMatcher(cast<hash<DataProviderExpression>>(arg), record_type, True),
        };
    }

    # returns the result of a part of the condition for a record, or nothing if it is unknown
    #
    # @param record the record as the service sent it
    # @param rec the record with its values read for the comparison
    private:internal *bool eval(hash<auto> node, hash<auto> record, hash<auto> rec) {
        if (node.fits) {
            if (node.fits.fits(rec)) {
                return True;
            }
            return node.fits_not.fits(rec) ? False : NOTHING;
        }
        if (node.hasKey("parts")) {
            if (node.op == DP_SEARCH_OP_NOT) {
                *bool rv = eval(node.parts[0], record, rec);
                return exists rv ? !rv : NOTHING;
            }
            # the value that decides the result: False for "and", True for "or"
            bool decides = node.op == DP_OP_OR;
            bool unknown = False;
            foreach hash<auto> part in (node.parts) {
                *bool rv = eval(part, record, rec);
                if (!exists rv) {
                    unknown = True;
                } else if (rv == decides) {
                    return decides;
                }
            }
            return unknown ? NOTHING : !decides;
        }
        if (!node.exp || MissingOps{node.op}) {
            return node.matcher.getResult(record);
        }
        bool in_list = node.op == DP_SEARCH_OP_IN || node.op == DP_OP_NOT_IN;
        list<auto> args = node.exp.args;
        # the question if a calculation has a value
        bool unset = !in_list && (map True, args, RestSchemaRecordWriteCondition::isUnset($1)) ? True : False;
        bool missing = False;
        foreach auto arg in (args) {
            if (DpqlParser::isItemScopedArg(node.exp, $#)
                || !RestSchemaRecordWriteCondition::isMissing(arg, record, unset)) {
                continue;
            }
            if (!in_list || !$#) {
                return;
            }
            missing = True;
        }
        if (unset && (node.op == DP_SEARCH_OP_EQ || node.op == DP_SEARCH_OP_NE)) {
            # 0 and False are values
            bool none = (map True, args, !RestSchemaRecordWriteCondition::isUnset(
                AbstractDataProvider::evalGenericConditionOperand(record, $1))) ? False : True;
            return none == (node.op == DP_SEARCH_OP_EQ);
        }
        *bool rv = node.matcher.getResult(record);
        # an element without a value in the list of "in": only a match with another one is known
        return missing && rv === (node.op == DP_OP_NOT_IN) ? NOTHING : rv;
    }

    # returns True if an operand has no value for a record
    #
    # @param unset if the condition asks if the operand has a value: then the result of a function such as "coalesce" is
    # not missing
    private:internal static bool isMissing(auto arg, hash<auto> record, bool unset) {
        if (arg instanceof hash<DataProviderFieldReference>) {
            return RestSchemaRecordWriteCondition::isUnset(
                AbstractDataProvider::evalGenericConditionOperand(record, arg));
        }
        if (arg.typeCode() == NT_LIST) {
            foreach auto elem in (arg) {
                if (RestSchemaRecordWriteCondition::isMissing(elem, record, unset)) {
                    return True;
                }
            }
            return False;
        }
        if (!(arg instanceof hash<DataProviderExpression>)) {
            return False;
        }
        if (MissingOps{OperatorAliasMap{arg.exp} ?? arg.exp}) {
            return !unset && RestSchemaRecordWriteCondition::isUnset(
                AbstractDataProvider::evalGenericConditionOperand(record, arg));
        }
        hash<DataProviderExpression> exp = cast<hash<DataProviderExpression>>(arg);
        foreach auto elem in (exp.args) {
            if (!DpqlParser::isItemScopedArg(exp, $#)
                && RestSchemaRecordWriteCondition::isMissing(elem, record, unset)) {
                return True;
            }
        }
        return False;
    }

    private:internal static bool isUnset(auto value) {
        return !exists value || value === NULL;
    }

    # returns the condition with each template reference replaced by its value, so that the value is checked as one that
    # is written in the condition
    #
    # raises TEMPLATE-RESOLUTION-ERROR if there is no such value, and WHERE-ERROR if it is not set
    private:internal static hash<DataProviderExpression> resolve(hash<DataProviderExpression> exp,
            *hash<auto> template_context) {
        list<auto!> args = ();
        foreach auto arg in (exp.args) {
            push args, arg instanceof hash<DataProviderExpression>
                ? RestSchemaRecordWriteCondition::resolve(cast<hash<DataProviderExpression>>(arg), template_context)
                : RestSchemaRecordWriteCondition::resolveValue(arg, template_context);
        }
        exp.args = args;
        return exp;
    }

    # returns the identity of a record with each template reference replaced by its value, so that one value is read,
    # compared and written
    #
    # raises TEMPLATE-RESOLUTION-ERROR if there is no such value, and WHERE-ERROR if it is not set or is a hash or a
    # list
    static hash<auto!> resolveIdentity(hash<auto> id, *hash<auto> template_context) {
        hash<auto!> rv = {};
        foreach hash<auto> i in (id.pairIterator()) {
            rv{i.key} = RestSchemaRecordWriteCondition::resolveValue(i.value, template_context);
            if (i.value instanceof hash<DataProviderTemplateReference> && rv{i.key}.typeCode() == NT_LIST) {
                throw "WHERE-ERROR", "a template reference for the identity of a record in the condition of an update "
                    "or a delete has a list as its value";
            }
        }
        return rv;
    }

    private:internal static auto resolveValue(auto value, *hash<auto> template_context) {
        if (value.typeCode() == NT_LIST) {
            list<auto!> rv = ();
            foreach auto elem in (value) {
                push rv, RestSchemaRecordWriteCondition::resolveValue(elem, template_context);
            }
            return rv;
        }
        if (!(value instanceof hash<DataProviderTemplateReference>)) {
            return value;
        }
        auto rv;
        try {
            rv = AbstractDataProvider::evalGenericExpressionValue({}, value, template_context);
        } catch (hash<ExceptionInfo> ex) {
            # the error is raised by code that has the value, so nothing of it is given on; a sandbox or security policy
            # denial and an error that ended the work of the thread keep their code
            throw RestSchemaRecordWriteCondition::isDenial(ex.err) || is_reader_failure(ex.err)
                ? ex.err
                : "TEMPLATE-RESOLUTION-ERROR",
                "a template reference in the condition of an update or a delete cannot be resolved";
        }
        RestSchemaRecordWriteCondition::checkResolved(rv);
        return rv;
    }

    # raises WHERE-ERROR if the value of a template reference is not set or is a hash, also in a list
    private:internal static checkResolved(auto value) {
        if (value.typeCode() == NT_LIST) {
            foreach auto elem in (value) {
                RestSchemaRecordWriteCondition::checkResolved(elem);
            }
            return;
        }
        if (RestSchemaRecordWriteCondition::isUnset(value) || value.typeCode() == NT_HASH) {
            throw "WHERE-ERROR", sprintf("a template reference in the condition of an update or a delete has %s",
                value.typeCode() == NT_HASH ? "a hash as its value" : "no value");
        }
    }

    # returns True for the code of a sandbox or security policy denial
    static bool isDenial(auto err) {
        return err.typeCode() == NT_STRING
            && (DpqlSandboxDenialErrorCodes{err} || err =~ /-(ACCESS|REGISTRATION)-DENIED$/ || err =~ /-SANDBOX-ERROR$/)
            ? True
            : False;
    }

    # returns the condition with each comparison of a value with a field turned round, so that the field is first
    private:internal static hash<DataProviderExpression> turn(hash<DataProviderExpression> exp) {
        string op = OperatorAliasMap{exp.exp} ?? exp.exp;
        if (Logical{op}) {
            list<auto!> args = ();
            foreach auto arg in (exp.args) {
                push args, arg instanceof hash<DataProviderExpression>
                    ? RestSchemaRecordWriteCondition::turn(cast<hash<DataProviderExpression>>(arg))
                    : arg;
            }
            exp.args = args;
            return exp;
        }
        if (Turned{op} && exp.args.size() == 2 && exp.args[1] instanceof hash<DataProviderFieldReference>
            && !(exp.args[0] instanceof hash<DataProviderFieldReference>)
            && !(exp.args[0] instanceof hash<DataProviderExpression>)) {
            return <DataProviderExpression>{"exp": Turned{op}, "args": (exp.args[1], exp.args[0])};
        }
        return exp;
    }

    # raises WHERE-ERROR if a field is used with a word that has a meaning of its own for the API, whatever the operator
    # is and wherever the word is in the comparison
    private:internal static checkWords(hash<DataProviderExpression> exp, hash<RestSchemaRecordTableInfo> table) {
        if (Logical{OperatorAliasMap{exp.exp} ?? exp.exp}) {
            foreach auto arg in (exp.args) {
                if (arg instanceof hash<DataProviderExpression>) {
                    RestSchemaRecordWriteCondition::checkWords(cast<hash<DataProviderExpression>>(arg), table);
                }
            }
            return;
        }
        hash<string, bool> fields = {};
        list<string> texts = ();
        RestSchemaRecordWriteCondition::getOperands(exp, \fields, \texts);
        foreach hash<RestSchemaRecordFilterInfo> rule in (table.filters) {
            if (!rule.special_values || !fields{rule.field}) {
                continue;
            }
            foreach string text in (texts) {
                if (exists (*string word = RestSchemaRecordWriteCondition::getSpecialWord(rule, text))) {
                    throw "WHERE-ERROR", sprintf("field %y: %y has a meaning of its own for the API and is not a value "
                        "of a record, so that it cannot be used in a condition of an update or a delete", rule.field,
                        word);
                }
            }
        }
    }

    # adds the names of the fields and the texts in a part of a condition
    private:internal static getOperands(auto arg, reference<hash<string, bool>> fields, reference<list<string>> texts) {
        if (arg instanceof hash<DataProviderFieldReference>) {
            fields{RestSchemaRecordFilter::getFieldName(cast<hash<DataProviderFieldReference>>(arg))} = True;
            return;
        }
        if (arg.typeCode() == NT_STRING) {
            push texts, arg;
            return;
        }
        foreach auto elem in (arg instanceof hash<DataProviderExpression>
            ? arg.args
            : (arg.typeCode() == NT_LIST ? arg : NOTHING)) {
            RestSchemaRecordWriteCondition::getOperands(elem, \fields, \texts);
        }
    }

    # returns True if a condition compares fields with values only, with the field first
    private:internal static bool isValueComparison(auto arg) {
        if (!(arg instanceof hash<DataProviderExpression>)) {
            return False;
        }
        string op = OperatorAliasMap{arg.exp} ?? arg.exp;
        if (op == DP_OP_AND || op == DP_OP_OR || op == DP_SEARCH_OP_NOT) {
            foreach auto part in (arg.args) {
                if (!RestSchemaRecordWriteCondition::isValueComparison(part)) {
                    return False;
                }
            }
            return True;
        }
        # Use the table's search operators after handling the logical ones above. The generic
        # "Comparison" group also contains functions such as is_blank(). DataProviderCondition
        # also accepts like and regex-match inside a condition, even though the table does not
        # offer them as top-level operations.
        if (!RestSchemaRecordFilter::SearchExpressions.hasKey(op) && op != DP_OP_LIKE && op != DP_OP_REGEX_MATCH) {
            return False;
        }
        if (!(arg.args[0] instanceof hash<DataProviderFieldReference>)) {
            return False;
        }
        foreach auto value in (arg.args[1..]) {
            if (value instanceof hash<DataProviderExpression> || value instanceof hash<DataProviderFieldReference>) {
                return False;
            }
        }
        return True;
    }

    # returns the condition with its values read as those of the records; for a boolean field, a number that is exactly
    # 1 or 0 is one of its values too
    #
    # raises WHERE-ERROR if a boolean field is compared with another number
    private:internal hash<DataProviderExpression> convert(hash<DataProviderExpression> exp,
            *hash<string, AbstractDataField> record_type) {
        if (exp.args[0] instanceof hash<DataProviderExpression>) {
            exp.args = map convert(cast<hash<DataProviderExpression>>($1), record_type), exp.args;
            return exp;
        }
        *string field = exp.args
            ? RestSchemaRecordFilter::getFieldName(cast<hash<DataProviderFieldReference>>(exp.args[0]))
            : NOTHING;
        *code<auto(auto)> to_value = exists field ? comparisons{field}.to_value : NOTHING;
        *AbstractDataProviderType type = exists field
            ? AbstractDataProvider::getFieldReferenceType(cast<hash<DataProviderFieldReference>>(exp.args[0]),
                record_type)
            : NOTHING;
        *string boolean = type && type.hasType() && type.getBaseTypeName() == "bool" ? field : NOTHING;
        if (!to_value && !exists boolean) {
            return exp;
        }
        list<auto!> args = (exp.args[0],);
        foreach auto value in (exp.args[1..]) {
            push args, RestSchemaRecordWriteCondition::convertValue(value, to_value, boolean);
        }
        exp.args = args;
        return exp;
    }

    # @param boolean the name of the field if it has boolean values
    private:internal static auto convertValue(auto value, *code<auto(auto)> to_value, *string boolean) {
        if (value.typeCode() == NT_LIST) {
            list<auto!> rv = ();
            foreach auto elem in (value) {
                push rv, RestSchemaRecordWriteCondition::convertValue(elem, to_value, boolean);
            }
            return rv;
        }
        if (!exists value || value === NULL || value instanceof hash<DataProviderTemplateReference>) {
            return value;
        }
        if (to_value) {
            value = to_value(value);
        }
        if (exists boolean && inlist(value.typeCode(), (NT_INT, NT_FLOAT, NT_NUMBER))) {
            if (value != 0 && value != 1) {
                throw "WHERE-ERROR", sprintf("field %y has boolean values, so that it cannot be compared with this "
                    "number in a condition of an update or a delete; true, false, 1 and 0 are accepted", boolean);
            }
            return value == 1;
        }
        return value;
    }

    # returns the condition with the field that holds the value of the option in the record
    private:internal static hash<DataProviderExpression> applyRule(hash<DataProviderExpression> exp,
            hash<string, hash<RestSchemaRecordFilterInfo>> rules) {
        *string field = RestSchemaRecordFilter::getFieldName(cast<hash<DataProviderFieldReference>>(exp.args[0]));
        *hash<RestSchemaRecordFilterInfo> rule = exists field
            ? rules{RestSchemaRecordFilter::ruleKey(field, OperatorAliasMap{exp.exp} ?? exp.exp)}
            : NOTHING;
        if (!rule || !rule.record_field.val()) {
            return exp;
        }
        foreach auto value in (RestSchemaRecordFilter::getInValues(exp)) {
            # the question if there is a value is one for the field itself
            if (!RestSchemaRecordWriteCondition::isUnset(value)) {
                exp.args[0] = <DataProviderFieldReference>{"field": rule.record_field};
                break;
            }
        }
        return exp;
    }

    # returns the word with a meaning of its own that a value is, if any
    static *string getSpecialWord(hash<RestSchemaRecordFilterInfo> rule, auto value) {
        if (value.typeCode() != NT_STRING || !value.isEncodingValid()) {
            return;
        }
        string lower = value.lwr();
        return (select keys rule.special_values, $1.lwr() == lower)[0];
    }
}
}
