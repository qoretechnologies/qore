# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DpqlSerializer.qc DPQL serializer implementation

/*  DpqlSerializer.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {

#! Operator precedence levels (lower = binds tighter)
/** Public since @ref DpqlSerializer::getOperatorPrecedence() and
    @ref DpqlSerializer::getArgumentContext() answer in them: a value a caller cannot name is one
    they cannot act on.

    The parser reads \c ! before a whole comparison (<tt>!\@a == 1</tt> is <tt>!(\@a == 1)</tt>), so \c ! binds looser
    than the comparison operators.

    @since DataProvider 3.8 (public)
*/
public const DPQL_PREC_PRIMARY = 0;
#! @copydoc DPQL_PREC_PRIMARY
public const DPQL_PREC_MULTIPLICATIVE = 1;
#! @copydoc DPQL_PREC_PRIMARY
public const DPQL_PREC_ADDITIVE = 2;
#! @copydoc DPQL_PREC_PRIMARY
public const DPQL_PREC_COMPARISON = 3;
#! @copydoc DPQL_PREC_PRIMARY
public const DPQL_PREC_UNARY = 4;
#! @copydoc DPQL_PREC_PRIMARY
public const DPQL_PREC_AND = 5;
#! @copydoc DPQL_PREC_PRIMARY
public const DPQL_PREC_OR = 6;
#! Precedence of prefix expression operators such as \c count and \c map
/** A prefix operator's last argument extends to the end of the enclosing expression, and its arguments are
    separated by commas, so it binds looser than every other operator: as an operand of another operator, or
    anywhere but last in a comma-separated argument list, it must be parenthesized.

    @since %DataProvider 3.9
*/
public const DPQL_PREC_PREFIX = 7;

#! Operator precedence by operator name (lower = binds tighter)
/** Shared, so that everything that renders an expression parenthesises it by the same rule the
    parser reads it by. Two renderers with two rules is two chances to be wrong, and both were:
    one stated something the author never wrote (parentheses around every nested operator), the
    other lost something they did.

    @since DataProvider 3.8
*/
public const DpqlOperatorPrecedence = {
        DP_OP_OR: DPQL_PREC_OR,
        DP_OP_AND: DPQL_PREC_AND,
        DP_SEARCH_OP_EQ: DPQL_PREC_COMPARISON,
        DP_SEARCH_OP_NE: DPQL_PREC_COMPARISON,
        DP_SEARCH_OP_LT: DPQL_PREC_COMPARISON,
        DP_SEARCH_OP_LE: DPQL_PREC_COMPARISON,
        DP_SEARCH_OP_GT: DPQL_PREC_COMPARISON,
        DP_SEARCH_OP_GE: DPQL_PREC_COMPARISON,
        DP_SEARCH_OP_BETWEEN: DPQL_PREC_COMPARISON,
        DP_SEARCH_OP_IN: DPQL_PREC_COMPARISON,
        DP_OP_NOT_IN: DPQL_PREC_COMPARISON,
        DP_SEARCH_OP_REGEX: DPQL_PREC_COMPARISON,
        DP_OP_REGEX_MATCH: DPQL_PREC_COMPARISON,
        DP_OP_REGEX_NMATCH: DPQL_PREC_COMPARISON,
        DP_SEARCH_OP_NOT: DPQL_PREC_UNARY,
        DP_OP_PLUS: DPQL_PREC_ADDITIVE,
        DP_OP_MINUS: DPQL_PREC_ADDITIVE,
        DP_OP_MULT: DPQL_PREC_MULTIPLICATIVE,
        DP_OP_DIV: DPQL_PREC_MULTIPLICATIVE,
        DP_OP_MOD: DPQL_PREC_MULTIPLICATIVE,
        DP_OP_MAP: DPQL_PREC_PREFIX,
        DP_OP_HASH_MAP: DPQL_PREC_PREFIX,
        DP_OP_SELECT: DPQL_PREC_PREFIX,
        DP_OP_FIRST: DPQL_PREC_PREFIX,
        DP_OP_ANY: DPQL_PREC_PREFIX,
        DP_OP_ALL: DPQL_PREC_PREFIX,
        DP_OP_COUNT: DPQL_PREC_PREFIX,
        DP_OP_TAKE: DPQL_PREC_PREFIX,
        DP_OP_DROP: DPQL_PREC_PREFIX,
        DP_OP_TAKEWHILE: DPQL_PREC_PREFIX,
        DP_OP_TAKEUNTIL: DPQL_PREC_PREFIX,
        # exists takes only a field reference, so nothing can come between it and its operand
        DP_OP_EXISTS: DPQL_PREC_PRIMARY,
};

#! Operators whose grouping cannot change the result
/** Re-parsing rebuilds a left-associative tree, so an argument at the same precedence as its
    parent comes back re-associated. For these operators that is harmless — \c a && (b && c) and
    <tt>(a</tt> && b) && c answer the same question — so the parentheses are noise and are dropped.

    Everything else keeps them, and \c + is deliberately not on this list: it concatenates when an
    operand is a string, so \c 1 + (2 + "a") is \c "12a" while \c 1 + 2 + "a" is \c "3a". Rendering
    one as the other is not a cosmetic difference.

    @since DataProvider 3.8
*/
public const DpqlAssociativeOperators = {
    DP_OP_AND: True,
    DP_OP_OR: True,
};

#! Serializer for DPQL (Data Provider Query Language) expressions
/** This class converts DataProviderExpression hashes back into human-readable
    DPQL query strings.

    @par Example:
    @code{.py}
DpqlSerializer ser();
hash<DataProviderExpression> exp = <DataProviderExpression>{
    "exp": "&&",
    "args": (
        <DataProviderExpression>{
            "exp": "==",
            "args": (<DataProviderFieldReference>{"field": "name"}, "John"),
        },
        <DataProviderExpression>{
            "exp": ">",
            "args": (<DataProviderFieldReference>{"field": "age"}, 18),
        },
    ),
};
string dpql = ser.serialize(exp);
# Result: @name == "John" && @age > 18
    @endcode
*/
public class DpqlSerializer {
    private {
        #! Expression map for rendering
        *hash<string, hash<DataProviderExpressionInfo>> expressions;
        #! Map of expression name to DPQL symbol (stripped of trailing "()")
        /** @since DataProvider 3.4
        */
        hash<string, string> name_to_symbol;
        #! Map of lowercase DPQL symbol to expression name (shared with DpqlParser)
        hash<string, string> symbol_to_name();
        #! Cached set of reserved identifiers
        *hash<string, bool> reserved_identifiers;

        #! Map of operators to their precedence
        const OperatorPrecedence = DpqlOperatorPrecedence;

        #! Arithmetic operators that take any number of arguments, evaluated as a left fold
        /** All other arithmetic and comparison operators take exactly two.

            @since %DataProvider 3.9
        */
        const NaryOperators = {
            DP_OP_PLUS: True,
            DP_OP_MULT: True,
        };

        #! Map of operators to their DPQL symbols
        const hash<string, string> OperatorSymbols = {
            DP_OP_OR: "||",
            DP_OP_AND: "&&",
            DP_SEARCH_OP_EQ: "==",
            DP_SEARCH_OP_NE: "!=",
            DP_SEARCH_OP_LT: "<",
            DP_SEARCH_OP_LE: "<=",
            DP_SEARCH_OP_GT: ">",
            DP_SEARCH_OP_GE: ">=",
            DP_SEARCH_OP_NOT: "!",
            DP_OP_PLUS: "+",
            DP_OP_MINUS: "-",
            DP_OP_MULT: "*",
            DP_OP_DIV: "/",
            DP_OP_MOD: "%",
        };
    }

    #! Creates a serializer with optional expression map
    /** @param expressions optional map of expression names to their info
    */
    constructor(*hash<string, hash<DataProviderExpressionInfo>> expressions) {
        self.expressions = expressions;
        if (expressions) {
            buildNameToSymbolMap();
            symbol_to_name = DpqlParser::getSymbolToNameMap(expressions);
        }
    }

    #! Builds a name-to-symbol lookup map from the expression map
    /** @since DataProvider 3.4
    */
    private buildNameToSymbolMap() {
        foreach string ename in (keys expressions) {
            hash<DataProviderExpressionInfo> info = expressions{ename};
            if (!info.symbol) {
                continue;
            }
            string sym = info.symbol;
            # Strip trailing () from display symbols (e.g. "substr()" -> "substr")
            if (sym =~ /\(\)$/) {
                sym = substr(sym, 0, sym.length() - 2);
            }
            name_to_symbol{ename} = sym;
        }
    }

    #! Returns the precedence of an operator (lower binds tighter)
    /** @param op the operator name

        @return its precedence, or @ref DPQL_PREC_PRIMARY for anything that is not an operator

        @since DataProvider 3.8
    */
    static int getOperatorPrecedence(string op) {
        return DpqlOperatorPrecedence{op} ?? DPQL_PREC_PRIMARY;
    }

    #! Returns the precedence context an operator's argument is rendered in
    /** The single answer to "does this argument need parentheses?", used by every renderer so that
        two of them cannot disagree. An argument is parenthesised exactly when its own precedence is
        LOOSER than the context returned here.

        The first argument never needs them: it is where left-associative parsing puts a
        same-precedence child back, so <tt>(1</tt> - 2) - 3 reads as \c 1 - 2 - 3 and comes back
        identical. A later argument does, because re-parsing would re-associate it — and
        \c 1 - (2 - 3) rendered as \c 1 - 2 - 3 is not the same expression, it is 2 rendered as -4.

        @ref DpqlAssociativeOperators are the exception: there the grouping cannot change the
        answer, so the parentheses would state something the author did not write.

        The operands of a comparison operator are additive expressions for the parser, the first one too: a
        comparison there needs parentheses, as <tt>1 < 2 < 3</tt> is not an expression.  A comparison after \c ! does
        not need them, but gets them, as <tt>!\@a == 1</tt> reads as if \c ! belonged to <tt>\@a</tt>.

        @param op the operator name
        @param argn the argument's position

        @return the precedence context to render that argument in

        @since DataProvider 3.8
    */
    static int getArgumentContext(string op, int argn) {
        int prec = DpqlSerializer::getOperatorPrecedence(op);
        if (prec == DPQL_PREC_COMPARISON || prec == DPQL_PREC_UNARY) {
            return DPQL_PREC_ADDITIVE;
        }
        return (!argn || DpqlAssociativeOperators{op}) ? prec : prec - 1;
    }

    #! Returns the precedence context a given argument of an operator is rendered in
    /** As @ref getArgumentContext(), but for the argument itself: \c ! directly after \c ! needs no parentheses
        (<tt>!!\@a</tt>)

        @param op the operator name
        @param argn the argument's position
        @param arg the argument

        @return the precedence context to render the argument in

        @since DataProvider 3.30
    */
    static int getOperandContext(string op, int argn, auto arg) {
        if (op == DP_SEARCH_OP_NOT && arg instanceof hash<DataProviderExpression> && arg.exp == DP_SEARCH_OP_NOT) {
            return DPQL_PREC_UNARY;
        }
        return DpqlSerializer::getArgumentContext(op, argn);
    }

    #! Returns the precedence context an element of a comma-separated argument list is rendered in
    /** The commas of an argument list delimit every operator except a prefix expression operator, which reads
        the commas that follow it as separating its own arguments; such an operator is therefore parenthesized
        anywhere but in the last position.

        @param argn the element's position
        @param count the number of elements in the list

        @return the precedence context to render that element in

        @since %DataProvider 3.9
    */
    static int getListElementContext(int argn, int count) {
        return argn < (count - 1) ? DPQL_PREC_OR : DPQL_PREC_OR + 1;
    }

    #! Serializes an expression to DPQL string
    /** @param exp the expression to serialize
        @return the DPQL string representation

        @throw DPQL-SERIALIZE-ERROR a two-argument operator in the expression has more arguments; they cannot be
        written without changing the expression's meaning
        @throw DPQL-SERIALIZE-ERROR the expression has more than @ref DpqlMaxExpressionLevels levels
        (since %DataProvider 3.51)
        @throw DPQL-SERIALIZE-ERROR a function-call expression has neither a symbol nor a name that parses back to
        the same expression (since %DataProvider 3.76)
    */
    string serialize(hash<DataProviderExpression> exp) {
        DpqlParser::checkLevels("DPQL-SERIALIZE-ERROR", exp);
        return serializeExpr(exp, DPQL_PREC_OR + 1);
    }

    #! Serializes an expression with context precedence
    /** @param exp the expression to serialize
        @param context_prec the precedence of the surrounding context
        @return the DPQL string representation
    */
    private string serializeExpr(hash<DataProviderExpression> exp, int context_prec) {
        string op = exp.exp;
        bool need_parens = getExpressionPrecedence(op) > context_prec;

        string result;

        switch (op) {
            case DP_OP_OR:
                result = serializeBinaryOp(exp.args, "||", op);
                break;

            case DP_OP_AND:
                result = serializeBinaryOp(exp.args, "&&", op);
                break;

            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
                result = serializeComparisonOp(exp.args, OperatorSymbols{op}, op);
                break;

            case DP_SEARCH_OP_NOT:
                result = serializeNotOp(exp.args);
                break;

            case DP_SEARCH_OP_BETWEEN:
                result = serializeBetweenOp(exp.args);
                break;

            case DP_SEARCH_OP_IN:
                result = serializeInOp(exp.args, False);
                break;

            case DP_OP_NOT_IN:
                result = serializeInOp(exp.args, True);
                break;

            case DP_SEARCH_OP_REGEX:
            case DP_OP_REGEX_MATCH:
                result = serializeRegexOp(exp.args, "=~");
                break;

            case DP_OP_REGEX_NMATCH:
                result = serializeRegexOp(exp.args, "!~");
                break;

            case DP_OP_PLUS:
            case DP_OP_MINUS:
            case DP_OP_MULT:
            case DP_OP_DIV:
            case DP_OP_MOD:
                result = serializeArithmeticOp(exp.args, OperatorSymbols{op}, op);
                break;

            case DP_EXPR_VALUE:
                # Value expression - just serialize the argument (field reference)
                result = serializeArg(exp.args[0], DPQL_PREC_PRIMARY);
                break;

            case DP_EXPR_TEMPLATE:
                # Template expression - serialize the template reference
                result = serializeArg(exp.args[0], DPQL_PREC_PRIMARY);
                break;

            case DP_OP_MAP:
            case DP_OP_HASH_MAP:
            case DP_OP_SELECT:
            case DP_OP_FIRST:
            case DP_OP_ANY:
            case DP_OP_ALL:
            case DP_OP_COUNT:
            case DP_OP_TAKE:
            case DP_OP_DROP:
            case DP_OP_TAKEWHILE:
            case DP_OP_TAKEUNTIL:
                result = serializePrefixOperator(op, exp.args);
                break;

            case DP_FUNC_INDEX:
            case DP_FUNC_SLICE:
            case DP_FUNC_KEY:
                # Render as sugar (base[n], base[items...], base.name, base{keys...}) if the accessor can be written
                # as one; otherwise as a call
                result = serializeAccessors(exp) ?? serializeFunctionCall(op, exp.args);
                break;

            case DP_FUNC_LIST_WILDCARD:
            case DP_FUNC_HASH_WILDCARD:
                result = serializeWildcard(exp);
                break;

            case DP_OP_EXISTS:
                result = serializeExists(exp.args);
                break;

            default:
                # Check for provider-specific infix comparison operators (e.g. "like")
                if (expressions{op} && expressions{op}.type == DET_Operator
                        && inlist("Comparison", expressions{op}.groups)
                        && exp.args.size() == 2) {
                    string sym = name_to_symbol{op} ?? op;
                    result = serializeComparisonOp(exp.args, sym, op);
                } else {
                    # Unknown operator - treat as function call
                    result = serializeFunctionCall(op, exp.args);
                }
        }

        if (need_parens) {
            return "(" + result + ")";
        }
        return result;
    }

    #! Returns the precedence of an expression, which decides if it is written in parentheses
    private int getExpressionPrecedence(string op) {
        return OperatorPrecedence{op}
            ?? (expressions{op} && inlist("Comparison", expressions{op}.groups)
                ? DPQL_PREC_COMPARISON : DPQL_PREC_PRIMARY);
    }

    #! Serializes \c exists and its field reference
    /** @throw DPQL-SERIALIZE-ERROR the operand is not a field reference with accessors that each read one key or one
        position

        @since DataProvider 3.11
    */
    private string serializeExists(list<auto> args) {
        if (args.size() != 1) {
            throw "DPQL-SERIALIZE-ERROR", sprintf("exists takes one field reference; got %d arguments", args.size());
        }
        if (*string issue = dp_exists_operand_issue(args[0])) {
            throw "DPQL-SERIALIZE-ERROR", sprintf("exists %s; got %y", issue, args[0]);
        }
        return "exists " + serializeArg(args[0], DPQL_PREC_PRIMARY);
    }

    #! Serializes a prefix expression operator
    private string serializePrefixOperator(string name, list<auto> args) {
        string sym = name_to_symbol{name} ?? name;
        list<string> arg_strs = ();
        for (int i = 0; i < args.size(); ++i) {
            int context_prec = DpqlSerializer::getListElementContext(i, args.size());
            # only the first argument follows the operator word; the others follow a comma
            arg_strs += i
                ? serializeArg(args[i], context_prec)
                : serializeArgAfterWord(args[i], context_prec);
        }
        return sym + " " + arg_strs.join(", ");
    }

    #! Serializes a binary operator with multiple arguments (&&, ||)
    private string serializeBinaryOp(list<auto> args, string symbol, string op) {
        list<string> parts = ();
        int argn = 0;
        foreach auto arg in (args) {
            parts += serializeArg(arg, DpqlSerializer::getArgumentContext(op, argn++));
        }
        return parts.join(" " + symbol + " ");
    }

    #! Serializes a comparison operator
    /** @throw DPQL-SERIALIZE-ERROR the operator has more than two arguments
    */
    private string serializeComparisonOp(list<auto> args, string symbol, string op) {
        if (args.size() < 2) {
            return "";
        }
        if (args.size() > 2) {
            throw "DPQL-SERIALIZE-ERROR", sprintf("operator %y takes 2 arguments; the expression has %d",
                symbol, args.size());
        }
        # each operand is written once and used for both forms, as the time for writing it again would double with each
        # level
        list<string> texts = map serializeArg($1, DPQL_PREC_OR + 1), args;
        string lhs = getGroupText(texts[0], args[0], DpqlSerializer::getArgumentContext(op, 0));
        string rhs = getGroupText(texts[1], args[1], DpqlSerializer::getArgumentContext(op, 1));
        # Not every operator word takes a list literal after it (DpqlParser::checkInfixList()), and a '-' (a
        # negative number) is read as a subtraction after a word; emit call syntax for an operand that starts with
        # '(' or '-', where a '(' or ',' comes before the argument, so it parses back to the same expression for
        # every operator
        if (symbol =~ /^[\p{L}_]/ && rhs =~ /^[(\-]/) {
            return serializeFunctionCall(op, args, texts);
        }
        return lhs + " " + symbol + " " + rhs;
    }

    #! Returns the text of an operand, in parentheses if the context needs them
    /** @param text the text of the operand without parentheses around it
        @param arg the operand
        @param context_prec the precedence of the surrounding context

        @return the text as serializeArg() returns it for the context

        @since %DataProvider 3.51
    */
    private string getGroupText(string text, auto arg, int context_prec) {
        return arg instanceof hash<DataProviderExpression> && getExpressionPrecedence(arg.exp) > context_prec
            ? "(" + text + ")"
            : text;
    }

    #! Serializes an arithmetic operator with correct precedence
    /** \c + and \c * take any number of arguments, which are evaluated as a left fold; they are written as a
        chain (\c a + b + c), which the parser reads back as the same left fold.  Each argument after the first is
        parenthesized when it is itself an operator of the same precedence, as re-parsing would otherwise
        re-associate it.  The other arithmetic operators take exactly two arguments.

        @throw DPQL-SERIALIZE-ERROR a two-argument operator has more than two arguments
    */
    private string serializeArithmeticOp(list<auto> args, string symbol, string op) {
        if (args.size() < 2) {
            return "";
        }
        if (args.size() > 2 && !NaryOperators{op}) {
            throw "DPQL-SERIALIZE-ERROR", sprintf("operator %y takes 2 arguments; the expression has %d",
                symbol, args.size());
        }
        list<string> parts = ();
        int argn = 0;
        foreach auto arg in (args) {
            parts += serializeArg(arg, DpqlSerializer::getArgumentContext(op, argn++));
        }
        return parts.join(" " + symbol + " ");
    }

    #! Serializes the NOT operator
    private string serializeNotOp(list<auto> args) {
        if (!args) {
            return "!";
        }
        # serializeArg already adds parentheses based on precedence
        return "!" + serializeArg(args[0], DpqlSerializer::getOperandContext(DP_SEARCH_OP_NOT, 0, args[0]));
    }

    #! Serializes the BETWEEN operator
    private string serializeBetweenOp(list<auto> args) {
        if (args.size() < 3) {
            return "";
        }
        # the parser reads each bound as an additive expression, so a looser one is written in parentheses
        return serializeArg(args[0], DPQL_PREC_ADDITIVE) + " between " +
            serializeArgAfterWord(args[1], DPQL_PREC_ADDITIVE) + " and " +
            serializeArgAfterWord(args[2], DPQL_PREC_ADDITIVE);
    }

    #! Serializes an operand that is written right after an operator word
    /** Such a word is \c between, its \c and, or the name of a prefix operator (\c map, \c take, ...).

        The tokenizer reads a \c '-' that follows a word as a subtraction, not as the sign of a number, and a \c '('
        that follows the name of a prefix operator as the start of a group, never of a list literal; a list literal
        that is a bound of \c between is refused.  An operand whose text starts with a
        negative number or with a list literal is therefore written in parentheses: <tt>(-1)</tt>, <tt>((1,2))</tt>.
        An operand that starts with a group is not, as its \c '(' is read as it is meant.

        @param arg the operand
        @param context_prec the precedence of the surrounding context

        @return the text of the operand
    */
    private string serializeArgAfterWord(auto arg, int context_prec) {
        string text = serializeArg(arg, context_prec);
        return text =~ /^-/ || (text =~ /^\(/ && startsWithListLiteral(arg, context_prec)) ? "(" + text + ")" : text;
    }

    #! Returns True if the \c '(' that the text of an operand starts with is the one of a list literal
    /** This cannot be told from the text, where a group looks the same, so the first operands of the expression are
        followed down to the value that is written first

        @param arg the operand, whose text starts with \c '('
        @param context_prec the precedence of the surrounding context

        @return True if a list literal is written first, False if a group is
    */
    private bool startsWithListLiteral(auto arg, int context_prec) {
        while (arg instanceof hash<DataProviderExpression>) {
            if (getExpressionPrecedence(arg.exp) > context_prec) {
                # the expression is written as a group
                return False;
            }
            switch (arg.exp) {
                case DP_EXPR_VALUE:
                case DP_EXPR_TEMPLATE:
                    context_prec = DPQL_PREC_PRIMARY;
                    break;

                case DP_FUNC_LIST_WILDCARD:
                case DP_FUNC_HASH_WILDCARD:
                    if (!exists serializeWildcardBody(arg.args[1], arg.exp)) {
                        # written as a group with "map"
                        return False;
                    }
                    context_prec = DPQL_PREC_PRIMARY;
                    break;

                default:
                    # any other expression whose text starts with '(' is written with its first operand first
                    context_prec = DpqlSerializer::getArgumentContext(arg.exp, 0);
                    break;
            }
            arg = arg.args[0];
        }
        return arg.typeCode() == NT_LIST;
    }

    #! Serializes the IN / NOT IN operator
    /** The parser reads a list among the values as its elements (<tt>\@x in ((1,2), 3)</tt> has three values), so an
        operator with a list among its values is written as a call, <tt>in(\@x, (1,2), 3)</tt>, whose arguments are read
        as they are.  One without values is written with the empty list, <tt>\@x in (())</tt>.
    */
    private string serializeInOp(list<auto> args, bool negated = False) {
        if (!args) {
            return "";
        }
        for (int i = 1; i < args.size(); ++i) {
            if (DpqlSerializer::isListValue(args[i])) {
                list<string> call_args = map serializeArg($1, DpqlSerializer::getListElementContext($#, args.size())),
                    args;
                return (negated ? DP_OP_NOT_IN : DP_SEARCH_OP_IN) + "(" + call_args.join(", ") + ")";
            }
        }
        string field = serializeArg(args[0], DPQL_PREC_ADDITIVE);
        if (args.size() == 1) {
            return field + (negated ? " not in (())" : " in (())");
        }
        list<string> values = ();
        for (int i = 1; i < args.size(); ++i) {
            values += serializeArg(args[i], DPQL_PREC_PRIMARY);
        }
        return field + (negated ? " not in (" : " in (") + values.join(", ") + ")";
    }

    #! Returns True if an operand is a list, also one written alone (@ref DP_EXPR_VALUE)
    private static bool isListValue(auto arg) {
        while (arg instanceof hash<DataProviderExpression> && arg.exp == DP_EXPR_VALUE) {
            arg = arg.args[0];
        }
        return arg.typeCode() == NT_LIST;
    }

    #! Serializes the REGEX operator
    /** @param args the operator argument list (left, pattern[, flags-list])
        @param op_sym the source-level operator symbol (\"=~\" or \"!~\")
    */
    private string serializeRegexOp(list<auto> args, string op_sym = "=~") {
        if (args.size() < 2) {
            return "";
        }
        string field = serializeArg(args[0], DPQL_PREC_ADDITIVE);
        string pattern = escapeRegexPattern(args[1].type() == "string" ? args[1] : string(args[1]));

        # Build flags from args[2] (list of flag name strings) or legacy individual int args
        string flags = "";
        if (args.size() > 2) {
            if (args[2].typeCode() == NT_LIST) {
                # New format: args[2] is a list of flag name strings
                foreach string flag in (args[2]) {
                    # Accept both short ("i") and long ("RE_Caseless") names
                    switch (flag) {
                        case "i":
                        case "RE_Caseless":
                            flags += "i";
                            break;
                        case "s":
                        case "RE_DotAll":
                            flags += "s";
                            break;
                        case "m":
                        case "RE_MultiLine":
                            flags += "m";
                            break;
                        case "x":
                        case "RE_Extended":
                            flags += "x";
                            break;
                        case "u":
                        case "RE_Unicode":
                            flags += "u";
                            break;
                        case "D":
                        case "RE_DollarEndOnly":
                            flags += "D";
                            break;
                    }
                }
            } else {
                # Legacy format: individual integer constants at args[2..]
                for (int i = 2; i < args.size(); ++i) {
                    if (args[i].typeCode() == NT_INT) {
                        switch (args[i]) {
                            case RE_Caseless:
                                flags += "i";
                                break;
                            case RE_DotAll:
                                flags += "s";
                                break;
                            case RE_MultiLine:
                                flags += "m";
                                break;
                            case RE_Extended:
                                flags += "x";
                                break;
                            case RE_Unicode:
                                flags += "u";
                                break;
                            case RE_DollarEndOnly:
                                flags += "D";
                                break;
                        }
                    }
                }
            }
        }

        return field + " " + op_sym + " /" + pattern + "/" + flags;
    }

    #! Escapes unescaped forward slashes in a regex pattern for DPQL `/pattern/` syntax
    /** Walks backslash escape pairs so an already-escaped `\/` (from a hand-built AST) is not escaped a second
        time into `\\/` (which would close the regex early), while a literal backslash before a slash (`\\/`) has
        its unescaped `/` escaped to `\\\/`.
    */
    private string escapeRegexPattern(string pattern) {
        if (index(pattern, "/") < 0) {
            return pattern;
        }
        string result = "";
        bool escaped = False;
        # Iterate by character so multibyte characters after a backslash are kept intact.
        foreach string ch in (pattern.iterator()) {
            if (escaped) {
                result += "\\" + ch;
                escaped = False;
            } else if (ch == "\\") {
                escaped = True;
            } else if (ch == "/") {
                result += "\\/";
            } else {
                result += ch;
            }
        }
        if (escaped) {
            result += "\\";
        }
        return result;
    }

    #! Resolves the DPQL function call name for an expression, verifying it parses back to the same expression
    /** Uses @ref DpqlParser::isCallNameFor() so reader and writer share one definition of a valid call name.
        Tries the expression's display symbol first, then its internal name; throws \c DPQL-SERIALIZE-ERROR naming
        the expression if neither parses back to \a name.
    */
    private string resolveCallName(string name) {
        *string mapped = name_to_symbol{name};
        if (mapped && DpqlParser::isCallNameFor(mapped, name, symbol_to_name)) {
            return mapped;
        }
        if (DpqlParser::isCallNameFor(name, name, symbol_to_name)) {
            return name;
        }
        throw "DPQL-SERIALIZE-ERROR", sprintf("expression %y cannot be serialized as a DPQL function call: "
            "neither its symbol (%y) nor its name parses back to %y", name, mapped, name);
    }

    #! Serializes a function call using the DPQL symbol
    /** Uses the symbol from the expression map when @ref DpqlParser::isCallNameFor() confirms it parses back to the
        same expression, falling back to the internal name otherwise (for example, @ref DP_OP_TERNARY has display
        symbol \c "?:" for UI/catalogue rendering, which is not a valid function call name in DPQL).

        @param name the name of the function or operator
        @param args the arguments
        @param texts the texts of the arguments without parentheses around them, if they have been written already

        @throw DPQL-SERIALIZE-ERROR an argument that must be written as a literal is not one, such as the format
        string of \c format, so the DPQL would not parse
        @throw DPQL-SERIALIZE-ERROR neither the expression's symbol nor its internal name parses back to \a name

        @since DataProvider 3.4 symbol-based output; DataProvider 3.18 arguments that must be written as literals
        are checked; %DataProvider 3.76 call names are validated through @ref DpqlParser::isCallNameFor()
    */
    private string serializeFunctionCall(string name, list<auto> args, *list<string> texts) {
        if (*hash<DpLiteralArgIssue> issue = dp_definition_literal_arg_issue(name, expressions{name}, args)) {
            throw "DPQL-SERIALIZE-ERROR", issue.msg;
        }
        string sym = resolveCallName(name);
        list<string> arg_strs = ();
        for (int i = 0; i < args.size(); ++i) {
            int context_prec = DpqlSerializer::getListElementContext(i, args.size());
            arg_strs += texts
                ? getGroupText(texts[i], args[i], context_prec)
                : serializeArg(args[i], context_prec);
        }
        return sym + "(" + arg_strs.join(", ") + ")";
    }

    #! Serializes an argument (value, field ref, or expression)
    private string serializeArg(auto arg, int context_prec) {
        if (arg === NOTHING) {
            return "null";
        }

        switch (arg.typeCode()) {
            case NT_HASH:
                if (arg instanceof hash<DataProviderTemplateReference>) {
                    return serializeTemplateRef(arg);
                }
                if (arg instanceof hash<DataProviderFieldReference>) {
                    return serializeFieldRef(arg);
                }
                if (arg instanceof hash<DataProviderExpression>) {
                    return serializeExpr(arg, context_prec);
                }
                # Structured hash literal
                return serializeStructuredLiteral(arg);

            case NT_LIST:
                # Structured list literal
                return serializeStructuredLiteral(arg);

            default:
                return serializeLiteral(arg);
        }
    }

    #! Serializes a template reference
    /** Uses the \c raw field for perfect round-trip fidelity. Falls back to reconstruction
        from parts if \c raw is empty (@ref templateReference())

        @since DataProvider 3.3
    */
    private string serializeTemplateRef(hash<auto> ref) {
        if (ref.raw) {
            return ref.raw;
        }
        return DpqlSerializer::templateReference(ref.tmpl_context, ref.tmpl_value);
    }

    #! Returns a template reference as DPQL writes it
    /** A value of letters, digits, \c _, <tt>.</tt> and \c * is written as it is (\c $local:order.id); any other value,
        and an empty one, is written in braces (\c $local:{order id}, \c $var:{}), as \c $local: without a value is
        not a template

        @param ctx the template context
        @param value the template value

        @return the template reference, which the parser reads as the same context and value

        @par Example:
        @code{.py}
# $local:{order id} == 1
string dpql = DpqlSerializer::templateReference("local", "order id") + " == 1";
        @endcode

        @since DataProvider 3.11
    */
    static string templateReference(string ctx, string value) {
        string result = "$" + ctx + ":";
        if (!value.val() || value =~ /[^a-zA-Z0-9_.*]/) {
            return result + "{" + value + "}";
        }
        return result + value;
    }

    #! Serializes a field reference
    private string serializeFieldRef(hash<auto> ref) {
        return DpqlSerializer::fieldReference(ref.field);
    }

    #! Returns the DPQL field reference for a field path, as the serializer writes it
    /** A path that the tokenizer reads bare, in any script, is written bare (<tt>\@order.id</tt>); any other is
        quoted (<tt>\@&quot;create.order-id&quot;</tt>, <tt>\@&quot;Unit\\.Price&quot;</tt>)

        @param field the field path (the \c field of a @ref DataProviderFieldReference)

        @return the field reference, which the parser reads as the same field path

        @par Example:
        @code{.py}
# @"Unit\.Price" > 100
string dpql = DpqlSerializer::fieldReference("Unit\\.Price") + " > 100";
        @endcode

        @since DataProvider 3.11
    */
    static string fieldReference(string field) {
        if (!DpqlTokenizer::isBareFieldName(field)) {
            return '@"' + DpqlSerializer::escapeFieldPath(field) + '"';
        }
        return "@" + field;
    }

    #! Returns an accessor or wildcard expression as the serializer writes it with accessors, or @ref nothing
    /** An index, slice or key accessor, or a list or hash wildcard, whose value is a field reference or another
        accessor is written as accessors after the field reference: <tt>\@orders[*].id</tt>, <tt>\@items[0]</tt>,
        <tt>\@h{a, &quot;b c&quot;}</tt>, <tt>\@prices{*}.amount</tt>.  Any other expression, or one whose indexes, keys or
        wildcard body cannot be written as accessors, gives @ref nothing.

        @param exp the expression

        @return the DPQL of the expression written with accessors, or @ref nothing

        @par Example:
        @code{.py}
# @orders[*].id
*string dpql = DpqlSerializer::accessorForm(DataProvider::parseDpqlExpression("@orders[*].id"));
        @endcode

        @since DataProvider 3.11
    */
    static *string accessorForm(hash<DataProviderExpression> exp) {
        # a serializer is only created for an accessor or a wildcard; this is called for every expression that
        # DataProvider::renderExpression() describes
        switch (exp.exp) {
            case DP_FUNC_INDEX:
            case DP_FUNC_SLICE:
            case DP_FUNC_KEY: {
                DpqlSerializer serializer();
                return serializer.serializeAccessors(exp);
            }

            case DP_FUNC_LIST_WILDCARD:
            case DP_FUNC_HASH_WILDCARD: {
                if (exp.args.size() != 2) {
                    return;
                }
                DpqlSerializer serializer();
                *string base = serializer.serializeAccessorBase(exp.args[0]);
                *string body = serializer.serializeWildcardBody(exp.args[1], exp.exp);
                return exists base && exists body ? base + DpqlWildcardAccessors{exp.exp} + body : NOTHING;
            }
        }
    }

    #! Returns the DPQL field reference to one key of a record
    /** A key that the tokenizer reads bare and that has no dot is written <tt>\@key</tt>; any other is quoted, with
        its dots escaped, as a dot in a field reference separates the parts of a path: the key <tt>Unit.Price</tt> is
        <tt>\@&quot;Unit\\.Price&quot;</tt>, and the key <tt>order-id</tt> is <tt>\@&quot;order-id&quot;</tt>

        @param key the key, such as the name of a field of a record type

        @return the field reference, which the parser reads as the field reference to the key

        @par Example:
        @code{.py}
# @"Unit\.Price" == 10
string dpql = DpqlSerializer::fieldReferenceForKey("Unit.Price") + " == 10";
        @endcode

        @since DataProvider 3.11
    */
    static string fieldReferenceForKey(string key) {
        if (DpqlTokenizer::isBareFieldName(key) && index(key, ".") < 0) {
            return "@" + key;
        }
        # the field path of the key has its dots escaped
        return '@"' + DpqlSerializer::escapeFieldPath(AbstractDataProvider::escapeFieldPathKey(key)) + '"';
    }

    #! Returns the DPQL field reference to a path of keys
    /** The keys are joined into a field path, each escaped with
        @ref AbstractDataProvider::escapeFieldPathKey() "AbstractDataProvider::escapeFieldPathKey()", and the path is
        written as the serializer writes a field reference: bare if the tokenizer reads it bare
        (<tt>\@create.items</tt>), quoted otherwise (<tt>\@&quot;create.order-id&quot;</tt>, <tt>\@&quot;order.Unit\\.Price&quot;</tt>)

        @param key_list the keys of the path, the first a field of the record

        @return the field reference, which the parser reads as the field reference to the path

        @par Example:
        @code{.py}
# @"create.order-id"
string dpql = DpqlSerializer::fieldReferenceForPath(("create", "order-id"));
        @endcode

        @since DataProvider 3.11
    */
    static string fieldReferenceForPath(list<string> key_list) {
        string path = (map AbstractDataProvider::escapeFieldPathKey($1), key_list).join(".");
        if (DpqlTokenizer::isBareFieldName(path)) {
            return "@" + path;
        }
        return '@"' + DpqlSerializer::escapeFieldPath(path) + '"';
    }

    #! Returns a key as it is written after the dot that follows an accessor
    /** After an accessor, <tt>.name</tt> is the key \c name (<tt>\@orders[*].id</tt>), and a key that is not a bare
        member name is quoted after the dot, where the quoted text is the one key, dots included:
        <tt>.\@&quot;Unit.Price&quot;</tt>; characters decoded by the parser (<tt>\\</tt>, <tt>&quot;</tt>,
        <tt>\\n</tt>, <tt>\\r</tt>, <tt>\\t</tt>) are escaped through @ref escapeQuotedText()

        @param key the key

        @return the text that follows the dot

        @par Example:
        @code{.py}
# @orders[*].@"Unit.Price"
string dpql = "@orders[*]." + DpqlSerializer::memberNameForKey("Unit.Price");
        @endcode

        @since DataProvider 3.11
    */
    static string memberNameForKey(string key) {
        if (DpqlSerializer::isBareMemberName(key)) {
            return key;
        }
        return "@" + DpqlSerializer::quoteString(key);
    }

    #! Escapes text for a DPQL double-quoted string or quoted field/member name
    /** Exact counterpart of @ref DpqlParser::unescapeString() and @ref DpqlParser::unescapeFieldName(): escapes
        <tt>\\</tt>, <tt>&quot;</tt>, line feed (<tt>\\n</tt>), carriage return (<tt>\\r</tt>) and tab
        (<tt>\\t</tt>), and keeps all other characters unchanged so no unknown escape is introduced for quoted field
        names.

        @param value the raw text

        @return the escaped text without surrounding quotes

        @since DataProvider 3.76
    */
    static string escapeQuotedText(string value) {
        if (index(value, "\\") < 0 && index(value, '"') < 0 && index(value, "\n") < 0
                && index(value, "\r") < 0 && index(value, "\t") < 0) {
            return value;
        }
        string result = "";
        foreach string c in (value.iterator()) {
            switch (c) {
                case '"':
                    result += '\"';
                    break;
                case "\\":
                    result += "\\\\";
                    break;
                case "\n":
                    result += "\\n";
                    break;
                case "\r":
                    result += "\\r";
                    break;
                case "\t":
                    result += "\\t";
                    break;
                default:
                    result += c;
            }
        }
        return result;
    }

    #! Returns text wrapped in DPQL double quotes, escaped through @ref escapeQuotedText()
    /** @param value the raw text

        @return a double-quoted DPQL string literal (or quoted text after <tt>\@</tt>)

        @since DataProvider 3.76
    */
    static string quoteString(string value) {
        return '"' + DpqlSerializer::escapeQuotedText(value) + '"';
    }

    #! Returns a field path as it is written between the quotes of <tt>\@"..."</tt>
    /** The dots of the path are written as they are, as they separate its parts in a quoted name too; a dot that
        is part of a key is escaped in the path (<tt>a\\.b</tt>) and is written so (<tt>\@&quot;a\\.b&quot;</tt>); all
        other characters (including any other backslash, quote, <tt>\\n</tt>, <tt>\\r</tt>, and <tt>\\t</tt>) are
        escaped through @ref escapeQuotedText()

        @param field the field path

        @return the text between the quotes, which the parser reads as the same field path

        @since DataProvider 3.11
    */
    static string escapeFieldPath(string field) {
        if (index(field, "\\") < 0) {
            return DpqlSerializer::escapeQuotedText(field);
        }
        string rv = "";
        list<string> chars = map $1, field.iterator();
        for (int i = 0; i < chars.size(); ++i) {
            string ch = chars[i];
            if (ch == "\\" && i + 1 < chars.size() && chars[i + 1] == ".") {
                # an escaped dot stays escaped
                rv += "\\.";
                ++i;
            } else {
                rv += DpqlSerializer::escapeQuotedText(ch);
            }
        }
        return rv;
    }

    #! Serializes a wildcard accessor as it is written: the source, <tt>[*]</tt> or \c {*}, and the accessors after it
    /** An expression for each item that the accessor syntax cannot write is written with \c map, which is what the
        wildcard means; this only happens with an expression that was not parsed from DPQL.

        @throw DPQL-SERIALIZE-ERROR the expression applies to the item itself and cannot be written in DPQL

        @since DataProvider 3.10
    */
    private string serializeWildcard(hash<DataProviderExpression> exp) {
        if (exp.args.size() != 2) {
            throw "DPQL-SERIALIZE-ERROR", sprintf("the wildcard accessor %y takes 2 arguments; the expression has %d",
                exp.exp, exp.args.size());
        }
        *string body = serializeWildcardBody(exp.args[1], exp.exp);
        if (exists body) {
            return serializeArg(exp.args[0], DPQL_PREC_PRIMARY) + DpqlWildcardAccessors{exp.exp} + body;
        }
        if (exp.exp == DP_FUNC_LIST_WILDCARD && DpqlSerializer::usesWildcardItem(exp.args[1])) {
            throw "DPQL-SERIALIZE-ERROR", sprintf("the expression for each item of the list wildcard %y cannot be "
                "written in DPQL", exp.args[1]);
        }
        return "(" + serializePrefixOperator(DP_OP_MAP, (exp.args[1], exp.args[0])) + ")";
    }

    #! Returns True if an expression for each item of a list wildcard uses the item itself
    /** The item of a nested list wildcard is that wildcard's own

        @since DataProvider 3.10
    */
    private static bool usesWildcardItem(auto arg) {
        if (!(arg instanceof hash<DataProviderExpression>)) {
            return False;
        }
        if (arg.exp == DP_FUNC_WILDCARD_ITEM) {
            return True;
        }
        if (arg.exp == DP_FUNC_LIST_WILDCARD) {
            return arg.args ? DpqlSerializer::usesWildcardItem(arg.args[0]) : False;
        }
        foreach auto a in (arg.args) {
            if (DpqlSerializer::usesWildcardItem(a)) {
                return True;
            }
        }
        return False;
    }

    #! Returns the accessors that follow a wildcard, or @ref nothing if they cannot be written as accessors
    /** @param body the expression evaluated for each item
        @param op the wildcard: @ref DP_FUNC_LIST_WILDCARD or @ref DP_FUNC_HASH_WILDCARD

        @since DataProvider 3.10
    */
    private *string serializeWildcardBody(auto body, string op) {
        if (body instanceof hash<DataProviderFieldReference>) {
            return serializeWildcardFieldPath(body.field, op);
        }
        if (!(body instanceof hash<DataProviderExpression>)) {
            return;
        }
        *string base;
        switch (body.exp) {
            case DP_FUNC_WILDCARD_ITEM:
                return op == DP_FUNC_LIST_WILDCARD && !body.args ? "" : NOTHING;

            case DP_FUNC_INDEX:
                if (body.args.size() == 2 && body.args[1].typeCode() == NT_INT
                        && exists (base = serializeWildcardBody(body.args[0], op))) {
                    return base + "[" + string(body.args[1]) + "]";
                }
                return;

            case DP_FUNC_SLICE:
                if (body.args.size() > 1 && areSliceArgsLiteral(body.args)
                        && exists (base = serializeWildcardBody(body.args[0], op))) {
                    return base + "[" + serializeSliceArgs(body.args) + "]";
                }
                return;

            case DP_FUNC_KEY:
                if (body.args.size() > 1 && areKeyArgsLiteral(body.args)
                        && exists (base = serializeWildcardBody(body.args[0], op))) {
                    # the base is written as accessors; after an accessor of the item, .name is a key too
                    return base + serializeKeyAccessor(body, body.args[0] instanceof hash<DataProviderExpression>
                        && inlist(body.args[0].exp, (DP_FUNC_INDEX, DP_FUNC_SLICE, DP_FUNC_KEY)));
                }
                return;

            case DP_FUNC_LIST_WILDCARD:
            case DP_FUNC_HASH_WILDCARD: {
                if (body.args.size() != 2 || !exists (base = serializeWildcardBody(body.args[0], op))) {
                    return;
                }
                *string inner = serializeWildcardBody(body.args[1], body.exp);
                return exists inner ? base + DpqlWildcardAccessors{body.exp} + inner : NOTHING;
            }
        }
    }

    #! Returns the field path that the accessors after a wildcard start with, or @ref nothing
    /** After <tt>[*]</tt> the path is written <tt>.name.name</tt>, or <tt>{&quot;key&quot;}</tt> for a single key that is not a
        name; after \c {*} it is the path after \c value

        @since DataProvider 3.10
    */
    private *string serializeWildcardFieldPath(string field, string op) {
        if (field == "") {
            # empty field path cannot collapse to "" (which parses as DP_FUNC_WILDCARD_ITEM, the item itself)
            return op == DP_FUNC_LIST_WILDCARD ? "{" + DpqlSerializer::quoteString("") + "}" : NOTHING;
        }
        list<string> path = AbstractDataProvider::getFieldPath(field);
        if (op == DP_FUNC_HASH_WILDCARD) {
            if (path[0] !== "value") {
                return;
            }
            splice path, 0, 1;
        }
        bool bare = True;
        foreach string name in (path) {
            if (!DpqlSerializer::isBareMemberName(name)) {
                bare = False;
                break;
            }
        }
        if (bare) {
            return path ? "." + path.join(".") : "";
        }
        if (op == DP_FUNC_LIST_WILDCARD && path.size() == 1) {
            return "{" + serializeString(path[0]) + "}";
        }
    }

    #! Returns True if a key can be written as <tt>.name</tt> after an accessor
    /** @param name the key

        @return True if the tokenizer reads the key as an identifier after a dot

        @since DataProvider 3.10
    */
    private static bool isBareMemberName(string name) {
        return name =~ /\A[\p{L}_](?:[\p{L}\p{M}\p{N}_]|-[a-zA-Z])*\z/
            && !DpqlKeywordIdentifiers{name.lwr()};
    }

    #! Returns True if an accessor arg is a literal: a value or a range, not an expression or a reference
    /** An accessor whose args are literals is written as an accessor (<tt>[0]</tt>, <tt>[1..3]</tt>,
        <tt>{key}</tt>); one with an expression, a field reference or a template reference among its args is written
        as a call (<tt>index(\@items, \@i)</tt>)

        @param arg an index, range or key of an accessor

        @return @ref True if the arg is written as it is in an accessor

        @since DataProvider 3.11 a field or template reference is not a literal
    */
    private bool isAccessorArgLiteral(auto arg) {
        if (arg.typeCode() == NT_HASH) {
            # a range is the only hash that is a literal: it has only the start and end keys; expressions (with
            # "exp") and field and template references are not literals
            return arg instanceof hash<DataProviderRangeSpec>
                || (arg && !(map 1, keys arg, $1 != "start" && $1 != "end"));
        }
        return True;
    }

    #! Returns True if the items of a slice (args[1..]) can be written between brackets
    /** Each item must be a position or a range of positions, as the parser reads nothing else there.  One position
        alone cannot be written so, as <tt>\@l[1]</tt> is the value at that position (@ref DP_FUNC_INDEX), not a list
        with it.
    */
    private static bool areSliceArgsLiteral(list<auto> args) {
        if (args.size() == 2 && args[1].typeCode() == NT_INT) {
            return False;
        }
        for (int i = 1; i < args.size(); ++i) {
            if (args[i].typeCode() != NT_INT && !DpqlSerializer::isPositionRange(args[i])) {
                return False;
            }
        }
        return True;
    }

    #! Returns True if a value is a range of positions with a start, an end or both
    private static bool isPositionRange(auto arg) {
        return arg.typeCode() == NT_HASH && !(map 1, keys arg, $1 != "start" && $1 != "end")
            && (exists arg.start || exists arg.end)
            && (!exists arg.start || arg.start.typeCode() == NT_INT)
            && (!exists arg.end || arg.end.typeCode() == NT_INT);
    }

    #! Returns True if all key args (args[1..]) are literals
    private bool areKeyArgsLiteral(list<auto> args) {
        for (int i = 1; i < args.size(); ++i) {
            if (!isAccessorArgLiteral(args[i])) {
                return False;
            }
        }
        return True;
    }

    #! Serializes slice arguments from a DP_FUNC_SLICE expression (args[1..])
    private string serializeSliceArgs(list<auto> args) {
        list<string> parts = ();
        for (int i = 1; i < args.size(); ++i) {
            auto item = args[i];
            if (item.typeCode() == NT_HASH && (item.hasKey("start") || item.hasKey("end"))) {
                # Range spec
                parts += serializeRange(item);
            } else {
                # Single index
                parts += string(item);
            }
        }
        return parts.join(",");
    }

    #! Serializes the key accessor of a DP_FUNC_KEY expression whose keys are literals, without its base
    /** A single key that is a name, after an accessor, is written <tt>.name</tt>, as the parser reads
        <tt>.name</tt> after an accessor (<tt>\@create.items[0].id</tt>); other keys are written <tt>{key}</tt>,
        quoted if they are not bare keys (<tt>{&quot;a b&quot;}</tt>).

        After a field reference, a key is always written <tt>{key}</tt>: <tt>\@a.b</tt> is the field \c a.b, not the
        key \c b of the field \c a, so that the expression is parsed back as it is.

        @param exp a DP_FUNC_KEY expression whose keys (args[1..]) are literals
        @param after_accessor @ref True if the base of the key is written as an accessor

        @return the accessor: <tt>.name</tt> or <tt>{keys}</tt>

        @since DataProvider 3.11
    */
    private string serializeKeyAccessor(hash<DataProviderExpression> exp, bool after_accessor) {
        if (after_accessor && exp.args.size() == 2 && exp.args[1].typeCode() == NT_STRING
                && DpqlSerializer::isBareMemberName(exp.args[1])) {
            return "." + exp.args[1];
        }
        return "{" + serializeKeyArgs(exp.args) + "}";
    }

    #! Returns an accessor written as accessors after its value, or @ref nothing if it cannot be written so
    /** An accessor (@ref DP_FUNC_INDEX, @ref DP_FUNC_SLICE, @ref DP_FUNC_KEY) is written as one (<tt>[0]</tt>,
        <tt>[1..3]</tt>, <tt>.name</tt>, <tt>{key}</tt>) when its indexes or keys are literals and its value is a
        field reference or another accessor written as one: the parser reads accessors only there.  After any other
        value (a wildcard, a template reference, a literal, a call or an operation), and with an index or key that
        is not a literal, it is written as a call (<tt>index(\@orders[*].id, 0)</tt>,
        <tt>index(\@items, \@i)</tt>), so that it is parsed back as it is.

        @param exp an accessor expression

        @return the accessor chain, starting with its field reference, or @ref nothing

        @since DataProvider 3.11
    */
    private *string serializeAccessors(hash<DataProviderExpression> exp) {
        if (!exp.args) {
            return;
        }
        *string base = serializeAccessorBase(exp.args[0]);
        if (!exists base) {
            return;
        }
        switch (exp.exp) {
            case DP_FUNC_INDEX:
                if (exp.args.size() == 2 && exp.args[1].typeCode() == NT_INT) {
                    return base + "[" + string(exp.args[1]) + "]";
                }
                return;

            case DP_FUNC_SLICE:
                if (exp.args.size() > 1 && areSliceArgsLiteral(exp.args)) {
                    return base + "[" + serializeSliceArgs(exp.args) + "]";
                }
                return;

            case DP_FUNC_KEY:
                if (exp.args.size() > 1 && areKeyArgsLiteral(exp.args)) {
                    # after an accessor, the parser reads .name as a key
                    return base + serializeKeyAccessor(exp, exp.args[0] instanceof hash<DataProviderExpression>
                        && exp.args[0].exp != DP_EXPR_VALUE);
                }
                return;
        }
    }

    #! Returns the value of an accessor if accessors can be written after it, or @ref nothing
    /** Accessors are written after a field reference (also a field reference written alone, which is written as the
        field reference) and after accessors written as accessors

        @param arg the value of an accessor (its first argument)

        @return the value as written before accessors, or @ref nothing if accessors cannot be written after it

        @since DataProvider 3.11
    */
    private *string serializeAccessorBase(auto arg) {
        if (arg instanceof hash<DataProviderFieldReference>) {
            return serializeFieldRef(arg);
        }
        if (!(arg instanceof hash<DataProviderExpression>)) {
            return;
        }
        switch (arg.exp) {
            case DP_EXPR_VALUE:
                if (arg.args.size() == 1 && arg.args[0] instanceof hash<DataProviderFieldReference>) {
                    return serializeFieldRef(arg.args[0]);
                }
                return;

            case DP_FUNC_INDEX:
            case DP_FUNC_SLICE:
            case DP_FUNC_KEY:
                return serializeAccessors(arg);
        }
    }

    #! Serializes key arguments from a DP_FUNC_KEY expression (args[1..])
    private string serializeKeyArgs(list<auto> args) {
        list<string> parts = ();
        for (int i = 1; i < args.size(); ++i) {
            string skey = string(args[i]);
            # a key that is not a bare name, or that is a keyword, is quoted
            parts += DpqlTokenizer::isBareKey(skey) ? skey : serializeString(skey);
        }
        return parts.join(", ");
    }

    #! Serializes a range: start..end, ..end, start..
    private string serializeRange(hash<auto> range) {
        string result = "";
        if (exists range.start) {
            result += string(range.start);
        }
        result += "..";
        if (exists range.end) {
            result += string(range.end);
        }
        return result;
    }

    #! Serializes a literal value
    private string serializeLiteral(auto value) {
        if (value === NOTHING) {
            return "null";
        }

        switch (value.typeCode()) {
            /* SQL NULL is a null literal, not an empty string.
            
               It fell through to the default branch, where `string(NULL)` is "" - so an
               expression holding a NULL serialized to `""` and parsed back as an empty string.
               A value that says "there is nothing here" came back saying "there is a string here
               and it is empty", which is a different assertion and a different answer. */
            case NT_NULL:
                return "null";

            case NT_STRING:
                return serializeString(value);

            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
                return string(value);

            case NT_BOOLEAN:
                return value ? "true" : "false";

            case NT_DATE:
                # Serialize dates as ISO-8601 literal
                return value.format("IF");

            case NT_BINARY:
                # Serialize binary as hex literal
                return "<" + value.toHex() + ">";

            case NT_LIST:
            case NT_HASH:
                return serializeStructuredLiteral(value);

            default:
                # For other types, try to convert to string
                return serializeString(string(value));
        }
    }

    #! Serializes list/hash literals using parse_to_qore_value-compatible syntax
    private string serializeStructuredLiteral(auto value) {
        switch (value.typeCode()) {
            case NT_LIST:
                return serializeStructuredList(value);
            case NT_HASH:
                return serializeStructuredHash(value);
            default:
                return serializeStructuredValue(value);
        }
    }

    private string serializeStructuredList(list<auto> value) {
        list<string> items = ();
        foreach auto item in (value) {
            items += serializeStructuredValue(item);
        }
        # A 1-element list needs a trailing comma so parse_to_qore_value() reads it back as a list, not a scalar
        if (items.size() == 1) {
            return "(" + items[0] + ",)";
        }
        return "(" + items.join(",") + ")";
    }

    private string serializeStructuredHash(hash<auto> value) {
        list<string> parts = ();
        foreach hash<auto> i in (value.pairIterator()) {
            parts += serializeStructuredKey(i.key) + "=" + serializeStructuredValue(i.value);
        }
        return "{" + parts.join(", ") + "}";
    }

    private string serializeStructuredKey(string key) {
        if (canEmitBareIdentifier(key)) {
            return key;
        }
        return serializeString(key);
    }

    private string serializeStructuredValue(auto value) {
        if (value === NOTHING) {
            return "null";
        }

        if (value.typeCode() == NT_STRING) {
            if (canEmitBareIdentifier(value)) {
                return value;
            }
            return serializeString(value);
        }

        if (value.typeCode() == NT_LIST || value.typeCode() == NT_HASH) {
            return serializeStructuredLiteral(value);
        }

        # "<0a0b>" is the binary literal of an expression, but text in a list or a hash literal
        if (value.typeCode() == NT_BINARY) {
            return "$hexdata<" + value.toHex() + ">";
        }

        return serializeLiteral(value);
    }

    #! Returns True if the string can be emitted without quoting
    private bool canEmitBareIdentifier(string value) {
        if (!(value =~ /\A[a-zA-Z_][a-zA-Z0-9_]*\z/)) {
            return False;
        }
        return !getReservedIdentifiers(){value.lwr()};
    }

    private hash<string, bool> getReservedIdentifiers() {
        if (reserved_identifiers) {
            return reserved_identifiers;
        }

        hash<string, bool> reserved = {
            "true": True,
            "false": True,
            "null": True,
        };

        if (expressions) {
            foreach string key in (keys expressions) {
                if (key =~ /\A[a-zA-Z_][a-zA-Z0-9_]*\z/) {
                    reserved{key.lwr()} = True;
                }
                hash<DataProviderExpressionInfo> info = expressions{key};
                if (info.name && info.name =~ /\A[a-zA-Z_][a-zA-Z0-9_]*\z/) {
                    reserved{info.name.lwr()} = True;
                }
                if (info.symbol && info.symbol =~ /\A[a-zA-Z_][a-zA-Z0-9_]*\z/) {
                    reserved{info.symbol.lwr()} = True;
                }
            }
        }

        reserved_identifiers = reserved;
        return reserved_identifiers;
    }

    #! Serializes a string with proper escaping
    private string serializeString(string value) {
        return DpqlSerializer::quoteString(value);
    }

    private {
        #! Names that must be quoted when emitted as a query alias or \c order \c by name
        const QueryQuotedNames = {
            "true": True,
            "false": True,
            "null": True,
            "and": True,
            "or": True,
            "not": True,
            "in": True,
            "between": True,
            "exists": True,
            "where": True,
            "output": True,
            "group": True,
            "by": True,
            "having": True,
            "order": True,
            "asc": True,
            "desc": True,
            "limit": True,
            "offset": True,
            "as": True,
        };
    }

    #! Formats an output alias or \c order \c by name as a bare identifier when safe, or a quoted string otherwise
    /** @param name the output or field name
        @return bare identifier or double-quoted string literal

        @since %DataProvider 3.80
    */
    static string formatQueryName(string name) {
        if (name =~ /\A[a-zA-Z_][a-zA-Z0-9_]*\z/ && !QueryQuotedNames{name.lwr()}) {
            return name;
        }
        return DpqlSerializer::quoteString(name);
    }

    #! Serializes a @ref DataProviderQuery to canonical single-provider DPQL query text
    /** Emits clauses in canonical order:
        <tt>[where &lt;cond&gt;] output (* | &lt;items&gt;) [group by &lt;fields&gt;] [having &lt;cond&gt;]
        [order by &lt;names&gt;] [limit &lt;n&gt;] [offset &lt;n&gt;]</tt>

        @param query the typed query specification to serialize
        @return canonical DPQL query text that round-trips back to an equivalent @ref DataProviderQuery

        @throw DPQL-SERIALIZE-ERROR if the query has an invalid shape, negative limit/offset, empty clause list,
        excessive expression depth/places, or unsupported joins

        @since %DataProvider 3.80
    */
    string serializeQuery(hash<DataProviderQuery> query) {
        # Forward-compatibility guard: joins have no text form
        hash<auto> raw = {} + query;
        if (raw.joins) {
            throw "DPQL-SERIALIZE-ERROR", "queries with joins cannot be serialized to DPQL query text";
        }
        if (exists query.limit && query.limit < 0) {
            throw "DPQL-SERIALIZE-ERROR", sprintf("limit must be >= 0, got %d", query.limit);
        }
        if (exists query.offset && query.offset < 0) {
            throw "DPQL-SERIALIZE-ERROR", sprintf("offset must be >= 0, got %d", query.offset);
        }
        if (exists query.output && !query.output) {
            throw "DPQL-SERIALIZE-ERROR", "output list cannot be empty (omit output for 'output *')";
        }
        if (exists query.group_by && !query.group_by) {
            throw "DPQL-SERIALIZE-ERROR", "group_by list cannot be empty";
        }
        if (exists query.order_by && !query.order_by) {
            throw "DPQL-SERIALIZE-ERROR", "order_by list cannot be empty";
        }

        list<auto> all_exprs = ();
        if (query.where_cond) {
            push all_exprs, query.where_cond;
        }
        if (query.having) {
            push all_exprs, query.having;
        }
        if (query.output) {
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                if (exists o.expression) {
                    push all_exprs, o.expression;
                }
            }
        }
        if (all_exprs) {
            DpqlParser::checkLevels("DPQL-SERIALIZE-ERROR", all_exprs);
        }

        list<string> clauses = ();

        if (query.where_cond) {
            push clauses, "where " + serialize(query.where_cond);
        }

        if (!exists query.output) {
            push clauses, "output *";
        } else {
            list<string> out_items = ();
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                if (!o.name.val()) {
                    throw "DPQL-SERIALIZE-ERROR", "output field name cannot be empty";
                }
                if (exists o.aggregate) {
                    if (o.aggregate == DataProviderAggregate::Count) {
                        if (exists o.expression) {
                            throw "DPQL-SERIALIZE-ERROR",
                                sprintf("output %y: Count aggregate must not specify an expression", o.name);
                        }
                        push out_items, "count() as " + DpqlSerializer::formatQueryName(o.name);
                    } else {
                        if (!exists o.expression) {
                            throw "DPQL-SERIALIZE-ERROR",
                                sprintf("output %y: aggregate %y requires an expression", o.name, o.aggregate);
                        }
                        push out_items, sprintf("%s(%s) as %s", o.aggregate,
                            serializeQueryValue(o.expression), DpqlSerializer::formatQueryName(o.name));
                    }
                } else {
                    if (o.expression instanceof hash<DataProviderFieldReference>) {
                        hash<DataProviderFieldReference> ref = cast<hash<DataProviderFieldReference>>(o.expression);
                        if (!ref.field.val()) {
                            throw "DPQL-SERIALIZE-ERROR",
                                sprintf("output %y: field reference cannot be empty", o.name);
                        }
                        list<string> fp = AbstractDataProvider::getFieldPath(ref.field);
                        string rendered = DpqlSerializer::fieldReference(ref.field);
                        if (fp.size() == 1 && fp[0] == o.name) {
                            push out_items, rendered;
                        } else {
                            push out_items, rendered + " as " + DpqlSerializer::formatQueryName(o.name);
                        }
                    } else if (o.expression instanceof hash<DataProviderExpression>) {
                        hash<DataProviderExpression> oexp = cast<hash<DataProviderExpression>>(o.expression);
                        string rendered = serialize(oexp);
                        # Parenthesize prefix operators (comma-taking) and 1-arg scalar sum/avg/min/max
                        # so round-tripping never confuses them with output item separators or query aggregates
                        bool wrap = DpqlPrefixOperatorSpecs.hasKey(oexp.exp)
                            || (DpqlQueryListReducerAggregates{oexp.exp} && oexp.args.size() == 1);
                        if (wrap) {
                            rendered = "(" + rendered + ")";
                        }
                        push out_items, rendered + " as " + DpqlSerializer::formatQueryName(o.name);
                    } else {
                        push out_items, serializeQueryValue(o.expression) + " as "
                            + DpqlSerializer::formatQueryName(o.name);
                    }
                }
            }
            push clauses, "output " + out_items.join(", ");
        }

        if (query.group_by) {
            list<string> gitems = ();
            foreach hash<DataProviderFieldReference> gf in (query.group_by) {
                if (!gf.field.val()) {
                    throw "DPQL-SERIALIZE-ERROR", "group_by field name cannot be empty";
                }
                push gitems, DpqlSerializer::fieldReference(gf.field);
            }
            push clauses, "group by " + gitems.join(", ");
        }

        if (query.having) {
            push clauses, "having " + serialize(query.having);
        }

        if (query.order_by) {
            list<string> oitems = ();
            foreach hash<DataProviderQueryOrder> ord in (query.order_by) {
                if (!ord.name.val()) {
                    throw "DPQL-SERIALIZE-ERROR", "order_by field name cannot be empty";
                }
                string item = DpqlSerializer::formatQueryName(ord.name);
                if (ord.desc) {
                    item += " desc";
                }
                push oitems, item;
            }
            push clauses, "order by " + oitems.join(", ");
        }

        if (exists query.limit) {
            push clauses, sprintf("limit %d", query.limit);
        }
        if (exists query.offset) {
            push clauses, sprintf("offset %d", query.offset);
        }

        return clauses.join(" ");
    }

    #! Serializes an output/aggregate expression value (field ref, expression, template ref, or literal)
    private string serializeQueryValue(auto value) {
        if (value instanceof hash<DataProviderExpression>) {
            return serialize(cast<hash<DataProviderExpression>>(value));
        }
        return serializeArg(value, DPQL_PREC_PREFIX);
    }
}

} # namespace DataProvider
