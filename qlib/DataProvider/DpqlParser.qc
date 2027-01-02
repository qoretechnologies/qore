# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DpqlParser.qc DPQL parser implementation

/*  DpqlParser.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! DPQL Parse result structure
/** Contains the result of parsing a DPQL expression, including the parsed expression,
    any diagnostic messages, and the token stream for syntax highlighting.
*/
public hashdecl DpqlParseResult {
    #! The parsed expression, if parsing was successful
    *hash<DataProviderExpression> expression;
    #! List of diagnostic messages (errors and warnings)
    list<hash<DpqlDiagnostic>> diagnostics;
    #! True if parsing was successful with no errors
    bool success;
    #! Token stream for syntax highlighting
    list<hash<DpqlTokenInfo>> tokens;
}

#! DPQL query parse result structure
/** Contains the result of parsing a DPQL query string, including the parsed @ref DataProviderQuery,
    any diagnostic messages with source positions, and the token stream for syntax highlighting.

    @since %DataProvider 3.80
*/
public hashdecl DpqlQueryParseResult {
    #! The parsed query, if parsing was successful
    *hash<DataProviderQuery> query;
    #! List of diagnostic messages (errors and warnings)
    list<hash<DpqlDiagnostic>> diagnostics;
    #! True if parsing was successful with no errors
    bool success;
    #! Token stream for syntax highlighting
    list<hash<DpqlTokenInfo>> tokens;
}

#! Map of lowercase DPQL query aggregate names to @ref DataProviderAggregate enum values
const hash<string, enum<DataProviderAggregate>> DpqlQueryAggregates = {
    "count": DataProviderAggregate::Count,
    "count_values": DataProviderAggregate::CountValues,
    "count_distinct": DataProviderAggregate::CountDistinct,
    "sum": DataProviderAggregate::Sum,
    "avg": DataProviderAggregate::Avg,
    "min": DataProviderAggregate::Min,
    "max": DataProviderAggregate::Max,
};

#! Query-only aggregate names that do not exist as scalar expressions
const hash<string, bool> DpqlQueryOnlyAggregates = {
    "count_values": True,
    "count_distinct": True,
};

#! Single-argument aggregates that share names with scalar list reducers
const hash<string, bool> DpqlQueryListReducerAggregates = {
    "sum": True,
    "avg": True,
    "min": True,
    "max": True,
};

#! Clause ordering ranks for single-provider DPQL queries
const hash<string, int> DpqlQueryClauseRank = {
    "where": 0,
    "output": 1,
    "group": 2,
    "having": 3,
    "order": 4,
    "limit": 5,
    "offset": 6,
};

#! The largest number of levels of an expression: of expressions, calls and pairs of parentheses inside each other
/** A DPQL text with more levels is refused with a \c DPQL-PARSE-ERROR (diagnostic \c DPQL-E015), and an expression
    given as a hash with more levels when it is verified, serialized or deserialized.

    The operands of a chain of the same operator without parentheses are on one level, however many there are, if the
    operator is <tt>||</tt>, <tt>&&</tt>, \c + or \c *. Each other binary operator (\c -, <tt>/</tt>, <tt>%</tt> and a
    change between operators) and each accessor after a field adds a level.

    @since %DataProvider 3.51
*/
public const DpqlMaxExpressionLevels = 128;

#! The largest number of levels of lists and hashes in an argument of an expression, with the expressions around them
/** Lists that hold only values can have more levels than expressions (@ref DpqlMaxExpressionLevels), as reading them
    takes less of the stack: with one expression around it, a list argument can have 224 lists inside each other.  An
    expression inside such lists is still refused if there are more than @ref DpqlMaxExpressionLevels levels around it.

    A hash that is no expression has a level as well, and so has each list in it.

    @since %DataProvider 3.69
    @since %DataProvider 3.71 hashes that are no expressions are counted
*/
public const DpqlMaxValueLevels = 224;

#! The largest number of places in an expression or in a condition
/** Each value, list, hash and expression has one place where it stands, so that a value that stands in several places
    counts once for each of them, with everything in it.  A typed field reference that is an argument of an expression
    has one place, and the hash that only marks a value in the JSON / YAML format (<tt>{"value": ...}</tt>) has none.
    The number is that of the whole expression or condition, with the values of its template references.

    An expression or a condition with more places is refused before it is read any further; the limit can't be changed.

    @see @ref dpql_places

    @since %DataProvider 3.71
*/
public const DpqlMaxPlaces = 1000000;

#! What a diagnostic says of an expression with too many levels
const string DpqlTooManyLevelsMessage = sprintf("This expression has too many levels: at most %d expressions, function "
    "calls and pairs of parentheses can be inside each other.", DpqlMaxExpressionLevels);

#! What an error or a diagnostic says of an expression or a condition with too many places
const string DpqlTooManyPlacesMessage = sprintf("This expression or condition is too large: at most %d values, lists, "
    "hashes and expressions can be in it, and what is in several places counts once for each of them.", DpqlMaxPlaces);

#! What an error or a diagnostic says of an expression with an argument with too many levels of lists or hashes
const string DpqlTooManyValueLevelsMessage = sprintf("This expression has a value with too many levels: at most "
    "%d lists, hashes and expressions can be inside each other.", DpqlMaxValueLevels);

#! The arithmetic operators that take any number of arguments and apply them from left to right
const hash<string, bool> DpqlChainOperators = {
    DP_OP_PLUS: True,
    DP_OP_MULT: True,
};

#! The comparison operators that are written with a sign between their two operands
const hash<auto> DpqlComparisonSigns = {
    DPQL_TOK_OP_EQ: DP_SEARCH_OP_EQ,
    DPQL_TOK_OP_NE: DP_SEARCH_OP_NE,
    DPQL_TOK_OP_STRICT_EQ: DP_OP_ABSOLUTE_EQ,
    DPQL_TOK_OP_STRICT_NE: DP_OP_ABSOLUTE_NE,
    DPQL_TOK_OP_LT: DP_SEARCH_OP_LT,
    DPQL_TOK_OP_LE: DP_SEARCH_OP_LE,
    DPQL_TOK_OP_GT: DP_SEARCH_OP_GT,
    DPQL_TOK_OP_GE: DP_SEARCH_OP_GE,
};

#! Prefix-operator argument counts for DPQL operators that evaluate arguments in a controlled context
const hash<auto> DpqlPrefixOperatorSpecs = {
    DP_OP_MAP: {"min": 2, "max": 3},
    DP_OP_HASH_MAP: {"min": 3, "max": 4},
    DP_OP_SELECT: {"min": 2, "max": 2},
    DP_OP_FIRST: {"min": 1, "max": 2},
    DP_OP_ANY: {"min": 1, "max": 2},
    DP_OP_ALL: {"min": 2, "max": 2},
    DP_OP_COUNT: {"min": 1, "max": 2},
    DP_OP_TAKE: {"min": 2, "max": 2},
    DP_OP_DROP: {"min": 2, "max": 2},
    DP_OP_TAKEWHILE: {"min": 2, "max": 2},
    DP_OP_TAKEUNTIL: {"min": 2, "max": 2},
};

#! The number of days in each month of a year that is not a leap year, as date diagnostics say them
const list<int> DpqlMonthDays = (31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31);

#! The parts of a date literal that date diagnostics check: the year, month and day, and the hour, minutes and seconds
const string DpqlDateLiteralParts = "^([0-9]{4})-([0-9]{2})-([0-9]{2})"
    "(?:[Tt ]([0-9]{2}):([0-9]{2})(?::([0-9]{2}))?)?";

#! The names of the months, as date diagnostics say them
const list<string> DpqlMonthNames = ("January", "February", "March", "April", "May", "June", "July", "August",
    "September", "October", "November", "December");

#! The tokens after a value that end the expression that it is in
/** @since %DataProvider 3.51
*/
const DpqlOperandEndTokens = {
    DPQL_TOK_COMMA: True,
    DPQL_TOK_RPAREN: True,
};

#! What a diagnostic says of \c exists without a field after it
const DpqlExistsNeedsFieldMessage = "'exists' needs a field after it, such as exists @name.";

#! What a diagnostic says of a <tt>.</tt> without a key after it
const DpqlDotNeedsKeyMessage = "A '.' must be followed by the name of a key: pick one from the list, or remove the "
    "'.'.";

#! What a diagnostic says of the list wildcard written with something else
const DpqlListWildcardAloneMessage = "[*] stands for every item, so it is written alone: write [*], with nothing else "
    "between the brackets.";

#! What a diagnostic says of the hash wildcard written with something else
const DpqlHashWildcardAloneMessage = "{*} stands for every value, so it is written alone: write {*}, with nothing "
    "else between the braces.";

#! What a diagnostic says of a ':' between a key and its value in a list or hash literal (qore#9596)
const DpqlColonSeparatorMessage = "Use '=' between a key and its value, such as {id=1, name=\"Ada\"}: a ':' doesn't "
    "separate them.";

#! What a diagnostic says of a key without quotes that has a ':' in a list or hash literal (qore#9596)
const DpqlColonKeyMessage = "Put a key that has a ':' in quotes, such as {\"a:b\"=1}, and use '=' between a key and "
    "its value.";

#! What a diagnostic says of an entry between braces without '=' (qore#9596)
const DpqlHashEntryNeedsEqMessage = "This entry has no '=': write each key and its value as key=value, such as "
    "{a=1, b=2}.";

#! What a diagnostic says of a bracket in a list or hash literal that no bracket closes: the opening and the closing one
const DpqlLiteralBracketMessage = "This '%s' isn't closed: add a '%s' after its last value, or put the text in quotes "
    "if the bracket belongs to it.";

#! A date with a time after a space, which a list or hash literal reads as one value although it has a space
const string DpqlSpacedDateTime = "^[0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}";

# The characters that end text without quotes in a list or hash literal
const hash<string, bool> DpqlLiteralDelimiters = map {$1: True}, (",", "=", "\"", "'", "(", "[", "{");

#! The closing character of each opening bracket of a list or hash literal, as Util::parse_to_qore_value() reads them
const hash<string, string> DpqlLiteralClosers = {
    "(": ")",
    "{": "}",
    "[": "]",
};

#! Parentheses that hold the arguments of a function call
const DpqlParenCall = "call";
#! Parentheses that hold the values after \c in
const DpqlParenList = "list";
#! Parentheses that group an expression
const DpqlParenGroup = "group";
#! Parentheses that hold the field of \c exists
const DpqlParenExists = "exists";

#! An example of each prefix expression operator, as diagnostics show them
/** @since DataProvider 3.11
*/
const hash<string, string> DpqlPrefixOperatorExamples = {
    DP_OP_MAP: "map @name, @users",
    DP_OP_HASH_MAP: "hash_map @name, @age, @users",
    DP_OP_SELECT: "select @users, @age >= 30",
    DP_OP_FIRST: "first @age >= 30, @users",
    DP_OP_ANY: "any @active, @users",
    DP_OP_ALL: "all @active, @users",
    DP_OP_COUNT: "count @users",
    DP_OP_TAKE: "take 2, @users",
    DP_OP_DROP: "drop 1, @users",
    DP_OP_TAKEWHILE: "takewhile @age < 35, @users",
    DP_OP_TAKEUNTIL: "takeuntil @age >= 35, @users",
};

#! The escapes of a quoted field name, as listed in messages
/** @since DataProvider 3.11
*/
public const DPQL_FIELD_NAME_ESCAPES = "\\\", \\\\, \\., \\n, \\r and \\t";

#! Infix operator words that compare text, and so take no list, although the type of their second argument allows it
/** They take a value of any type, which is compared as its text (qore#10031)

    @since %DataProvider 3.37
*/
const DpqlTextOperators = {
    DP_OP_STARTS_WITH: True,
    DP_OP_ENDS_WITH: True,
};

#! The tokens that start a value and that cannot follow a value
/** An identifier can follow a value as an operator word (\c in, \c between, \c and, \c like)

    @since DataProvider 3.11
*/
const DpqlValueStartTokens = {
    DPQL_TOK_STRING: True,
    DPQL_TOK_NUMBER: True,
    DPQL_TOK_BOOLEAN: True,
    DPQL_TOK_NULL: True,
    DPQL_TOK_DATE: True,
    DPQL_TOK_BINARY: True,
    DPQL_TOK_LIST: True,
    DPQL_TOK_HASH: True,
    DPQL_TOK_TEMPLATE: True,
};

#! The wildcard accessor expressions, which are written as accessors and not as function calls
/** @since DataProvider 3.10
*/
const hash<string, string> DpqlWildcardAccessors = {
    DP_FUNC_LIST_WILDCARD: "[*]",
    DP_FUNC_HASH_WILDCARD: "{*}",
    DP_FUNC_WILDCARD_ITEM: "",
};

#! The result of comparing a value with itself, by comparison operator
const hash<string, bool> DpqlSelfComparisonResults = {
    DP_SEARCH_OP_EQ: True,
    DP_SEARCH_OP_LE: True,
    DP_SEARCH_OP_GE: True,
    DP_SEARCH_OP_NE: False,
    DP_SEARCH_OP_LT: False,
    DP_SEARCH_OP_GT: False,
};

#! The operators whose result depends only on their arguments, so that identical arguments give the same result
const hash<string, bool> DpqlDeterministicOperators = {
    DP_EXPR_VALUE: True,
    DP_OP_PLUS: True,
    DP_OP_MINUS: True,
    DP_OP_MULT: True,
    DP_OP_DIV: True,
    DP_OP_MOD: True,
};

#! Parser for DPQL (Data Provider Query Language) expressions
/** This class provides parsing of DPQL query expressions into DataProviderExpression
    structures. It implements a recursive descent parser for the DPQL grammar.

    The parser supports:
    - Comparison operators: ==, !=, ===, !==, <, <=, >, >=
    - Logical operators: &&, ||, !
    - Range operators: between X and Y
    - Collection operators: in (val1, val2, ...)
    - Regex matching: =~ /pattern/flags
    - Function calls: func(arg1, arg2, ...)
    - Field references: \c \@field, <tt>\@\"field with spaces\"</tt>
    - Literals: strings, numbers, booleans, null

    @par Example:
    @code{.py}
DpqlParser parser();
hash<DataProviderExpression> exp = parser.parse('@name == "John" && @age > 18');
# Returns: {"exp": "&&", "args": [{"exp": "==", "args": [{"field": "name"}, "John"]}, ...]}
    @endcode
*/
public class DpqlParser {
    private {
        #! Tokenizer instance
        DpqlTokenizer tokenizer;
        #! Collected errors
        list<hash<DpqlDiagnostic>> errors = ();
        #! The positions in "errors" of the warnings of argument types that come from the types of the record's fields
        list<int> field_type_warnings = ();
        #! Token stream for result
        list<hash<DpqlTokenInfo>> tokens = ();
        #! True if the tokenizer raised an error, so that a token may be missing in "tokens"
        bool read_failed = False;
        #! The next token, once the tokenizer has been asked for it; it has not been read yet
        *hash<DpqlTokenInfo> next_tok;
        #! True if the next token is known not to be whitespace, or if there is none
        bool whitespace_skipped = False;
        #! The number of characters read to find the closing brackets in list and hash literals
        int literal_chars_ahead = 0;
        #! The usual start of the words that stand for the quoted values of a list or hash literal
        const LiteralWord = "dpqlstr";
        #! Available expressions (for validation)
        *hash<string, hash<DataProviderExpressionInfo>> expressions;
        #! Map of DPQL symbol to expression name (for symbol-based lookup)
        /** @since DataProvider 3.4
        */
        hash<string, string> symbol_to_name;
        #! The operators that are words (@ref getOperatorWords())
        hash<string, bool> operator_words;
        #! The list literal after an infix operator word: its token, the word and if the operator takes more arguments
        *hash<auto> word_list;
        #! Available fields for type resolution
        /** @since DataProvider 3.4
        */
        *hash<string, AbstractDataField> fields;
        #! Current line number for error reporting
        int line = 1;
        #! Current column number for error reporting
        int column = 1;
        #! The opening parenthesis directly following a prefix operator name
        /** A group there is the operator's first argument, unless it holds a comma-separated list, which is
            function-call syntax and is reported as such

            @since %DataProvider 3.9
        */
        *hash<DpqlTokenInfo> prefix_op_paren_tok;
        #! The prefix operator name token preceding \c prefix_op_paren_tok
        /** @since %DataProvider 3.9
        */
        *hash<DpqlTokenInfo> prefix_op_name_tok;
        #! The last token read that is not a space or a line break, which a diagnostic of a missing value names
        *hash<DpqlTokenInfo> last_tok;
        #! The number of calls and pairs of parentheses around the current position
        /** @since %DataProvider 3.51
        */
        int nesting = 0;
        #! The number of negations, prefix operators and wildcards around the current position
        /** They are counted by themselves, so that the parentheses around their operands do not halve the number of
            levels that a text can have

            @since %DataProvider 3.51
        */
        int operator_nesting = 0;
        #! The levels of the deepest expression read since a method for an expression set it to 0
        /** Each method that reads an expression with operands sets it to 0 first, adds a level when it makes the
            expression, and leaves the larger one of this value and the value before it

            @since %DataProvider 3.51
        */
        int levels = 0;
        #! True if the first value of the expression that is read next has been read: it is \c first_value
        /** @since %DataProvider 3.51
        */
        bool has_first_value = False;
        #! The first value of the expression that is read next (see \c has_first_value)
        /** @since %DataProvider 3.51
        */
        auto first_value;
        #! The levels of \c first_value
        /** @since %DataProvider 3.51
        */
        int first_levels = 0;
        #! True while parsing a DPQL query (never True during condition parse()/parseWithInfo())
        bool in_query_mode = False;
        #! Recorded token spans from the most recent parseQueryWithInfo() for positioned validation
        *hash<auto> query_spans;
    }

    #! Creates a parser with optional expression map and fields for validation
    /** @param expressions optional map of expression names to their info for validation
        @param fields optional map of field names to their definitions for type resolution

        @since DataProvider 3.4 added fields parameter
    */
    constructor(*hash<string, hash<DataProviderExpressionInfo>> expressions,
            *hash<string, AbstractDataField> fields) {
        self.expressions = expressions;
        self.fields = fields;
        symbol_to_name = DpqlParser::getSymbolToNameMap(expressions);
        operator_words = DpqlParser::getOperatorWords(expressions);
    }

    #! Builds a symbol-to-name lookup map from the expression map
    /** Maps DPQL symbols (with trailing "()" stripped) to their internal expression names
        (the keys in the expression map). This allows the parser to accept symbol-based
        syntax in DPQL text while storing the canonical name in \c exp.exp.

        Keys are stored lowercased: DPQL surface symbols are case-insensitive like the
        \c BETWEEN / \c IN keywords, and the infix-operator path looks up the lowercased
        token — camelCase symbols (e.g. \c startsWith) could never match case-sensitively
        (issue #5348).

        @param expressions the expression map

        @return the names of the expressions by lower-case symbol

        @since %DataProvider 3.4; public since %DataProvider 3.76
    */
    static hash<string, string> getSymbolToNameMap(
            *hash<string, hash<DataProviderExpressionInfo>> expressions) {
        hash<string, string> rv();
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
            rv{sym.lwr()} = ename;
        }
        return rv;
    }

    #! Returns True if \a candidate can be written as a DPQL function call name that parses back to \a ename
    /** Uses @ref DpqlTokenizer and the parser's own identifier and resolution rules so the serializer and parser
        share one definition of a valid call name.

        @param candidate the candidate identifier (an expression's symbol or internal name)
        @param ename the internal expression name that the call must resolve back to
        @param symbol_to_name the lowercase-symbol-to-name map from @ref getSymbolToNameMap()

        @return \c True if <tt>candidate(...)</tt> tokenizes as a single identifier and parses as a function call
        whose expression name is \a ename

        @since %DataProvider 3.76
    */
    static bool isCallNameFor(string candidate, string ename, *hash<string, string> symbol_to_name) {
        if (!candidate.val()) {
            return False;
        }
        DpqlTokenizer tok(candidate);
        hash<DpqlTokenInfo> first = tok.next();
        if (first.type != DPQL_TOK_IDENTIFIER || first.value != candidate || tok.next().type != DPQL_TOK_EOF) {
            return False;
        }
        string lwr = candidate.lwr();
        if (lwr == DP_OP_EXISTS) {
            return False;
        }
        string resolved = symbol_to_name{lwr} ?? candidate;
        if (resolved != ename) {
            return False;
        }
        if (DpqlPrefixOperatorSpecs{resolved}.val() || exists DpqlWildcardAccessors{resolved}) {
            return False;
        }
        return True;
    }

    #! Returns the operators that are words
    /** The infix operators, after which an operand comes, are the comparison operators of the expression map that are
        written between their arguments, and \c between with its \c and.  The values after \c in are not an operand but
        arguments, which can be any expressions.  The prefix operators are \c map, \c take, \c any and the others that
        are written before their arguments.

        @param expressions the expression map

        @return the words in lower case as keys; the value is \c True for an infix and \c False for a prefix operator

        @since %DataProvider 3.37
    */
    static hash<string, bool> getOperatorWords(*hash<string, hash<DataProviderExpressionInfo>> expressions) {
        hash<string, bool> rv = map {$1.lwr(): False}, keys DpqlPrefixOperatorSpecs;
        foreach hash<auto> i in (DpqlParser::getSymbolToNameMap(expressions).pairIterator()) {
            if (DpqlParser::isInfixOperator(expressions{i.value})) {
                # the values after "in" are arguments
                if (i.key != "in") {
                    rv{i.key} = True;
                }
            } else if (DpqlPrefixOperatorSpecs{i.value}) {
                rv{i.key} = False;
            } else {
                # the expression map gives the word of a prefix operator another meaning
                remove rv{i.key};
            }
        }
        return rv + {"between": True, "and": True};
    }

    #! Returns True if an expression is a comparison operator that is written between its arguments
    private static bool isInfixOperator(hash<DataProviderExpressionInfo> info) {
        return info.type == DET_Operator && inlist("Comparison", info.groups) && info.args.size() >= 2;
    }

    #! Resolves a DPQL surface symbol to the internal expression name
    /** Symbol lookup is case-insensitive (lowercased keys — see buildSymbolToNameMap());
        the canonical-name fallback stays exact-case.
    */
    private string resolveExpressionName(string token_name) {
        *string ename = symbol_to_name{token_name.lwr()};
        if (ename) {
            return ename;
        }
        if (expressions{token_name}) {
            return token_name;
        }
        return token_name;
    }

    #! Parses a DPQL expression string
    /** @param text the DPQL expression to parse
        @return the parsed DataProviderExpression

        @throw DPQL-PARSE-ERROR if the expression contains syntax errors; the description gives the position and the
        message of the first diagnostic (<tt>DPQL parse error at line 1, column 4: ...</tt>), and the argument is the
        list of diagnostics

        @since %DataProvider 3.11 the description gives the position of the first diagnostic before its message, as a
        message is a sentence that says how to make the text valid
        @since %DataProvider 3.33 a list or hash literal with an expression (\c %EVAL=) or a placeholder that reads a
        file or a URL (such as <tt>$&lt;...&gt;</tt> or <tt>$json&lt;...&gt;</tt>) raises \c DPQL-PARSE-ERROR
        (\c DPQL-E013) for all calling code, as a literal holds only literal values and inline data (see
        @ref Util::parse_to_qore_literal_value() "parse_to_qore_literal_value()"); before, it raised
        \c PERMISSION-DENIED for code restricted from the @ref Qore::DOM_EMBEDDED_LOGIC "EMBEDDED_LOGIC" functional
        domain, and the expression was evaluated or the location read for other code
    */
    hash<DataProviderExpression> parse(string text) {
        hash<DpqlParseResult> result = parseWithInfo(text);
        if (!result.success) {
            string msg = "DPQL parse error";
            if (result.diagnostics) {
                msg += sprintf(" at line %d, column %d: %s", result.diagnostics[0].line, result.diagnostics[0].column,
                    result.diagnostics[0].message);
            }
            throw "DPQL-PARSE-ERROR", msg, result.diagnostics;
        }
        return result.expression;
    }

    #! Parses a DPQL expression with full diagnostic information
    /** @param text the DPQL expression to parse
        @return a DpqlParseResult containing the expression, diagnostics, and tokens
    */
    hash<DpqlParseResult> parseWithInfo(string text) {
        # Reset state
        errors = ();
        field_type_warnings = ();
        tokens = ();
        remove prefix_op_paren_tok;
        remove prefix_op_name_tok;
        remove last_tok;
        nesting = 0;
        operator_nesting = 0;
        levels = 0;
        has_first_value = False;
        remove first_value;
        remove word_list;
        read_failed = False;
        remove next_tok;
        whitespace_skipped = False;

        # Initialize tokenizer
        tokenizer = new DpqlTokenizer(text, operator_words);

        # Parse the expression
        *hash<DataProviderExpression> exp;
        bool parse_failed = False;
        try {
            skipWhitespace();
            if (!atEnd()) {
                auto parsed = parseOrExpr();
                skipWhitespace();
                if (!atEnd()) {
                    hash<DpqlTokenInfo> tok = peek();
                    # a token that the tokenizer could not read has been reported by it
                    if (tok.type != DPQL_TOK_ERROR) {
                        addError(getTrailingTokenMessage(tok), "DPQL-E001", tok);
                    }
                }
                # Wrap non-expression results (field references, bare values) in a value expression
                # This only happens at the top level, not for nested expressions or function args
                if (parsed instanceof hash<DataProviderExpression>) {
                    exp = parsed;
                } else if (parsed instanceof hash<DataProviderTemplateReference>) {
                    exp = <DataProviderExpression>{
                        "exp": DP_EXPR_TEMPLATE,
                        "args": (parsed,),
                    };
                } else {
                    exp = <DataProviderExpression>{
                        "exp": DP_EXPR_VALUE,
                        "args": (parsed,),
                    };
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # a PERMISSION-DENIED error is not a syntax error; a literal raises none, as it is read as literal values
            # only (qore#9695); an error that ended the work of the thread says nothing about the text
            if (ex.err == "PERMISSION-DENIED" || isWorkEnded(ex.err)) {
                rethrow;
            }
            parse_failed = True;
            if (ex.err != "DPQL-PARSE-ERROR") {
                addError(sprintf("Internal parser error: %s", ex.desc), "DPQL-E001",
                    line, column, line, column);
            }
        }

        # Collect all tokens for syntax highlighting, also those that were not parsed after an error; those that were
        # parsed are not read again, unless a token could not be read, as the stack ended or the text is not valid UTF-8
        # there; the latter raises its error here
        if (read_failed) {
            tokenizer = new DpqlTokenizer(text, operator_words);
            tokens = ();
        }
        tokens += tokenizer.getAllTokens();

        # Get the errors of all tokens (these should come first)
        list<hash<DpqlDiagnostic>> tokenizer_errors = tokenizer.getErrors();

        # Prepend tokenizer errors (they should come first)
        errors = tokenizer_errors + errors;

        # Determine success: warnings don't count as failures
        bool has_errors = (select errors, $1.severity == "error") ? True : False;

        return <DpqlParseResult>{
            "expression": exp,
            "diagnostics": errors,
            "success": !parse_failed && !has_errors,
            "tokens": tokens,
        };
    }

    #! Validates an expression against available fields
    /** @param exp the expression to validate
        @param fields the available fields
        @return a list of diagnostic messages for any validation errors
    */
    list<hash<DpqlDiagnostic>> validate(hash<DataProviderExpression> exp,
            hash<string, AbstractDataField> fields) {
        if (*string problem = DpqlParser::getLevelProblem(exp)) {
            return (DpqlParser::getTooManyLevelsDiagnostic(problem),);
        }
        list<hash<DpqlDiagnostic>> diags = ();
        validateExprRecursive(exp, fields, \diags);
        return diags;
    }

    #! Validates search expression rules (only applied in search context)
    /** Enforces rules about field references and server-supported vs local-only operators
        in search expressions (where_cond for find/update/delete).

        These rules are ONLY applied when \a server_expressions is provided (search context).
        In non-search contexts (e.g., value mapping, transformation pipelines), any expression
        is valid without restriction.

        @param exp the parsed expression to validate
        @param server_expressions the provider-specific expressions (server-supported operators)
        @return a list of diagnostic messages for search expression rule violations

        @since DataProvider 3.4
    */
    list<hash<DpqlDiagnostic>> validateSearchExpression(hash<DataProviderExpression> exp,
            hash<string, hash<DataProviderExpressionInfo>> server_expressions) {
        if (*string problem = DpqlParser::getLevelProblem(exp)) {
            return (DpqlParser::getTooManyLevelsDiagnostic(problem),);
        }
        list<hash<DpqlDiagnostic>> diags = ();

        # DPQL-E040: Check that at least one top-level condition references a field
        if (!expressionHasFieldRef(exp)) {
            diags += <DpqlDiagnostic>{
                "severity": "error",
                "message": "A search condition must compare at least one field of the records, for example "
                    "@status == \"open\".",
                "code": "DPQL-E040",
                "line": 1,
                "column": 1,
                "end_line": 1,
                "end_column": 1,
            };
        }

        # Walk the expression tree checking server-supported vs local-only operator rules
        validateSearchExprRecursive(exp, server_expressions, \diags, True);

        return diags;
    }

    #! Recursively validates search expression rules
    /** @param exp the expression to validate
        @param server_expressions server-supported expressions
        @param diags output diagnostics list
        @param is_top_level True if this expression is at the top level or inside &&/||
    */
    private validateSearchExprRecursive(hash<DataProviderExpression> exp,
            hash<string, hash<DataProviderExpressionInfo>> server_expressions,
            reference<list<hash<DpqlDiagnostic>>> diags, bool is_top_level) {
        # &&/|| are structural — recurse into children at the same level
        if (exp.exp == DP_OP_AND || exp.exp == DP_OP_OR) {
            # DPQL-E043: Check if the provider supports AND/OR at top level
            if (is_top_level && !server_expressions{exp.exp}) {
                string op_name = exp.exp == DP_OP_AND ? "&&" : "||";
                diags += <DpqlDiagnostic>{
                    "severity": "error",
                    "message": sprintf("This data provider cannot search with %s at the top level. Join the "
                        "conditions with operators it supports, or search in separate steps.", op_name),
                    "code": "DPQL-E043",
                    "line": 1,
                    "column": 1,
                    "end_line": 1,
                    "end_column": 1,
                };
            }
            foreach auto arg in (exp.args) {
                if (arg instanceof hash<DataProviderExpression>) {
                    validateSearchExprRecursive(arg, server_expressions, \diags, is_top_level);
                }
            }
            return;
        }

        # NOT operator
        if (exp.exp == DP_SEARCH_OP_NOT) {
            bool is_server = server_expressions.hasKey(exp.exp);
            if (!is_server) {
                # Local-only NOT — check for field refs inside
                checkNoFieldRefsInLocalOp(exp, exp.exp, server_expressions, \diags);
            } else {
                # Server NOT — recurse normally
                foreach auto arg in (exp.args) {
                    if (arg instanceof hash<DataProviderExpression>) {
                        validateSearchExprRecursive(arg, server_expressions, \diags, False);
                    }
                }
            }
            return;
        }

        # For all other expressions: check server-supported vs local-only rules
        bool is_server_op = server_expressions.hasKey(exp.exp);

        if (is_server_op) {
            # DPQL-E044: Server operator — at least one arg must be a field reference
            if (exp.args.size() > 0 && isComparisonOp(exp.exp)) {
                bool has_field_ref = False;
                foreach auto arg in (exp.args) {
                    if (arg instanceof hash<DataProviderFieldReference>) {
                        has_field_ref = True;
                        break;
                    }
                }
                if (!has_field_ref) {
                    string op_sym = getOpSymbol(exp.exp);
                    diags += <DpqlDiagnostic>{
                        "severity": "error",
                        "message": sprintf("Server operator '%s' requires a record field reference "
                            "(e.g., `@field_name %s value`). The server needs to know which "
                            "field to compare.", op_sym, op_sym),
                        "code": "DPQL-E044",
                        "line": 1,
                        "column": 1,
                        "end_line": 1,
                        "end_column": 1,
                    };
                }
            }
            # Recurse into nested expression args (e.g., value-side expressions)
            foreach auto arg in (exp.args) {
                if (arg instanceof hash<DataProviderExpression>) {
                    validateSearchExprRecursive(arg, server_expressions, \diags, False);
                }
            }
        } else {
            # Local-only operator
            # DPQL-E041: local-only op with field ref
            if (expressionHasFieldRef(exp)) {
                # Find the first field ref for the error message
                *string field_name = findFirstFieldRef(exp);
                string op_sym = getOpSymbol(exp.exp);
                # Build list of server operator symbols for guidance
                list<string> server_ops = ();
                foreach string sname in (keys server_expressions) {
                    if (isComparisonOp(sname)) {
                        server_ops += getOpSymbol(sname);
                    }
                }
                string server_list = server_ops ? server_ops.join(", ") : "(none available)";
                diags += <DpqlDiagnostic>{
                    "severity": "error",
                    "message": sprintf("Operator '%s' is evaluated locally, not on the data provider "
                        "server. Field references like '@%s' can only be used with server-supported "
                        "operators (%s). Use a server operator, or remove the field reference.",
                        op_sym, field_name ?? "field", server_list),
                    "code": "DPQL-E041",
                    "line": 1,
                    "column": 1,
                    "end_line": 1,
                    "end_column": 1,
                };
            }
        }
    }

    #! Checks that a local-only operator subtree contains no field references
    private checkNoFieldRefsInLocalOp(hash<DataProviderExpression> exp, string parent_op,
            hash<string, hash<DataProviderExpressionInfo>> server_expressions,
            reference<list<hash<DpqlDiagnostic>>> diags) {
        foreach auto arg in (exp.args) {
            if (arg instanceof hash<DataProviderFieldReference>) {
                string op_sym = getOpSymbol(parent_op);
                diags += <DpqlDiagnostic>{
                    "severity": "error",
                    "message": sprintf("@%s cannot be used inside %s: this data provider compares fields only "
                        "at the top level. Move the comparison of @%s out of %s.", arg.field, op_sym, arg.field,
                        op_sym),
                    "code": "DPQL-E042",
                    "line": 1,
                    "column": 1,
                    "end_line": 1,
                    "end_column": 1,
                };
            } else if (arg instanceof hash<DataProviderExpression>) {
                checkNoFieldRefsInLocalOp(arg, parent_op, server_expressions, \diags);
            }
        }
    }

    #! Returns True if the expression tree contains any field references
    private bool expressionHasFieldRef(auto node) {
        if (node instanceof hash<DataProviderFieldReference>) {
            return True;
        }
        if (node instanceof hash<DataProviderExpression>) {
            return any expressionHasFieldRef($1), node.args;
        }
        return False;
    }

    #! Finds the first field reference name in an expression tree
    private *string findFirstFieldRef(auto node) {
        if (node instanceof hash<DataProviderFieldReference>) {
            return node.field;
        }
        if (node instanceof hash<DataProviderExpression>) {
            foreach auto arg in (node.args) {
                *string name = findFirstFieldRef(arg);
                if (name) {
                    return name;
                }
            }
        }
        return NOTHING;
    }

    #! Returns True if the expression name is a comparison operator
    private bool isComparisonOp(string exp_name) {
        switch (exp_name) {
            case DP_SEARCH_OP_EQ:
            case DP_SEARCH_OP_NE:
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
            case DP_SEARCH_OP_BETWEEN:
            case DP_SEARCH_OP_IN:
            case DP_SEARCH_OP_REGEX:
            case DP_OP_REGEX_MATCH:
            case DP_OP_REGEX_NMATCH:
                return True;
        }
        # Check for provider-specific comparison operators (e.g. "like")
        if (expressions{exp_name} && inlist("Comparison", expressions{exp_name}.groups)) {
            return True;
        }
        return False;
    }

    #! Returns True if the expression uses DPQL prefix-operator syntax
    private bool isPrefixExpressionOperator(string exp_name) {
        return DpqlPrefixOperatorSpecs{exp_name}.val();
    }

    #! Returns the DPQL symbol for an operator name
    private string getOpSymbol(string exp_name) {
        # For built-in ops, the name IS the symbol
        if (exp_name =~ /^[^a-zA-Z]/ || exp_name == "between" || exp_name == "in"
                || exp_name == "regex") {
            return exp_name;
        }
        # Check expression map for a symbol
        if (expressions{exp_name} && expressions{exp_name}.symbol) {
            string sym = expressions{exp_name}.symbol;
            if (sym =~ /\(\)$/) {
                sym = substr(sym, 0, sym.length() - 2);
            }
            return sym;
        }
        return exp_name;
    }

    #! Returns True if an argument of an expression is evaluated for each item of a source, not on the record
    /** The field references in such an argument refer to the fields of each item of the source, not to the fields
        of the record that the expression is evaluated on, so a walker that collects or validates the fields of the
        record must not descend into it (DPQL validation does not).  The arguments evaluated for each item are:
        - \c map (<tt>map body, source[, filter]</tt>): the body and the filter
        - \c hash_map (<tt>hash_map key, value, source[, filter]</tt>): the key, the value and the filter
        - \c select (<tt>select source, predicate</tt>) and \c count_if: the predicate
        - \c first, \c any and \c count with two arguments (<tt>first predicate, source</tt>): the predicate; with
          one argument, it is the source
        - \c all, \c takewhile and \c takeuntil (<tt>all predicate, source</tt>): the predicate
        - the wildcard accessors @ref DP_FUNC_LIST_WILDCARD and @ref DP_FUNC_HASH_WILDCARD
          (<tt>\@orders[*].id</tt>, <tt>\@prices{*}.amount</tt>): the expression after the wildcard, whose
          accessors on the item itself start from @ref DP_FUNC_WILDCARD_ITEM, which has no arguments

        Every other argument, including the source of each of these and the count of \c take and \c drop, is
        evaluated on the record.

        @param exp the expression
        @param pos the position of the argument (0-based)

        @return True if the argument at \a pos is evaluated for each item of a source, so that its field references
        are fields of the item; False for any other argument and for a position that is not an argument

        @par Example:
        @code{.py}
# map @id, @orders, @active: the body (0) and the filter (2) refer to the fields of each order
hash<DataProviderExpression> exp = DataProvider::parseDpqlExpression("map @id, @orders, @active");
# (True, False, True)
list<bool> scoped = map DpqlParser::isItemScopedArg(exp, $#), exp.args;

# @orders[*].id: the expression after [*] (1) refers to the fields of each order; the source (0) does not
exp = DataProvider::parseDpqlExpression("@orders[*].id");
# (False, True)
scoped = map DpqlParser::isItemScopedArg(exp, $#), exp.args;
        @endcode

        @since DataProvider 3.10.1
    */
    static bool isItemScopedArg(hash<DataProviderExpression> exp, int pos) {
        if (pos < 0 || pos >= exp.args.size()) {
            return False;
        }
        switch (exp.exp) {
            case DP_OP_MAP:
                return pos == 0 || pos == 2;
            case DP_OP_HASH_MAP:
                return pos != 2;
            case DP_OP_SELECT:
            case DP_FUNC_COUNT_IF:
                return pos == 1;
            case DP_OP_FIRST:
            case DP_OP_ANY:
            case DP_OP_COUNT:
                # the one-argument form is the source
                return exp.args.size() == 2 && pos == 0;
            case DP_OP_ALL:
            case DP_OP_TAKEWHILE:
            case DP_OP_TAKEUNTIL:
                return pos == 0;
            case DP_FUNC_LIST_WILDCARD:
            case DP_FUNC_HASH_WILDCARD:
                return pos == 1;
        }
        return False;
    }

    #! Recursively validates an expression
    private validateExprRecursive(hash<DataProviderExpression> exp,
            hash<string, AbstractDataField> fields, reference<list<hash<DpqlDiagnostic>>> diags) {
        # the field of exists is looked for, not read: a field that the record type does not have is not an error
        if (exp.exp == DP_OP_EXISTS) {
            return;
        }
        # Validate each argument
        foreach auto arg in (exp.args) {
            # an argument evaluated for each item of a source refers to the fields of the item
            if (DpqlParser::isItemScopedArg(exp, $#)) {
                continue;
            }
            if (arg.typeCode() == NT_HASH) {
                if (arg.hasKey("field")) {
                    # Field reference - check top-level field, then nested segments while each level is closed
                    string field_name = arg.field;
                    list<string> path = AbstractDataProvider::getFieldPath(field_name);
                    *string err;
                    if (!fields.hasKey(path[0])) {
                        err = path.size() == 1
                            ? sprintf("Unknown field '%s'", field_name)
                            : sprintf("Unknown field '%s' in '%s' (at top level)", path[0], field_name);
                    } else {
                        hash<DataProviderFieldReference> ref = arg instanceof hash<DataProviderFieldReference>
                            ? cast<hash<DataProviderFieldReference>>(arg)
                            : <DataProviderFieldReference>{"field": field_name, "field_path": path};
                        err = AbstractDataProvider::getFieldReferencePathProblem(ref, fields);
                    }
                    if (err) {
                        diags += <DpqlDiagnostic>{
                            "severity": "error",
                            "message": err,
                            "code": "DPQL-E010",
                            "line": 1,
                            "column": 1,
                            "end_line": 1,
                            "end_column": 1,
                        };
                    }
                } else if (arg.hasKey("exp")) {
                    # Nested expression
                    validateExprRecursive(arg, fields, \diags);
                }
            }
        }

        # Validate logical operator arguments (&&, ||, !): their operands are conditions
        if (exp.exp == DP_OP_AND || exp.exp == DP_OP_OR || exp.exp == DP_SEARCH_OP_NOT) {
            string op_name = exp.exp == DP_OP_AND ? "AND" : (exp.exp == DP_OP_OR ? "OR" : "NOT");
            for (int i = 0; i < exp.args.size(); ++i) {
                *AbstractDataProviderType arg_type = inferArgType(exp.args[i]);
                if (arg_type && !AbstractDataProvider::isConditionType(arg_type)) {
                    diags += <DpqlDiagnostic>{
                        "severity": "warning",
                        "message": sprintf("Part %d of the %s evaluates to %s, but each part of a condition must "
                            "evaluate to true or false. Compare the value instead, for example "
                            "@status == \"open\".", i + 1, op_name, getTypeSentenceForm(arg_type)),
                        "code": "DPQL-W004",
                        "line": 1,
                        "column": 1,
                        "end_line": 1,
                        "end_column": 1,
                    };
                }
            }
        }

        # Validate comparison operator cross-type compatibility
        if (exp.exp == DP_SEARCH_OP_EQ || exp.exp == DP_SEARCH_OP_NE
                || exp.exp == DP_SEARCH_OP_LT || exp.exp == DP_SEARCH_OP_LE
                || exp.exp == DP_SEARCH_OP_GT || exp.exp == DP_SEARCH_OP_GE) {
            if (exp.args.size() >= 2) {
                *AbstractDataProviderType lhs_type = inferArgType(exp.args[0]);
                *AbstractDataProviderType rhs_type = inferArgType(exp.args[1]);
                if (lhs_type && rhs_type
                        && lhs_type.getName() != "any" && rhs_type.getName() != "any"
                        && !lhs_type.isAssignableFrom(rhs_type)
                        && !rhs_type.isAssignableFrom(lhs_type)) {
                    string op_sym;
                    switch (exp.exp) {
                        case DP_SEARCH_OP_EQ: op_sym = "=="; break;
                        case DP_SEARCH_OP_NE: op_sym = "!="; break;
                        case DP_SEARCH_OP_LT: op_sym = "<"; break;
                        case DP_SEARCH_OP_LE: op_sym = "<="; break;
                        case DP_SEARCH_OP_GT: op_sym = ">"; break;
                        case DP_SEARCH_OP_GE: op_sym = ">="; break;
                    }
                    diags += <DpqlDiagnostic>{
                        "severity": "warning",
                        "message": sprintf("Type mismatch in comparison: left side is '%s', right side "
                            "is '%s' (operator '%s')", lhs_type.getName(), rhs_type.getName(), op_sym),
                        "code": "DPQL-W005",
                        "line": 1,
                        "column": 1,
                        "end_line": 1,
                        "end_column": 1,
                    };
                }
            }
        }

        # A comparison of a value with itself, or of two literal values, has the same result for every record
        if (DpqlSelfComparisonResults.hasKey(exp.exp) && exp.args.size() == 2) {
            checkConstantComparison(exp, \diags);
        }

        # Arithmetic operand types: an operand that the operator cannot use would be converted silently
        if (ExpressionTypes::ArithmeticAccepts{exp.exp}) {
            checkArithmeticOperands(exp, \diags);
        }

        # Validate between type compatibility (all 3 args should be compatible)
        if (exp.exp == DP_SEARCH_OP_BETWEEN && exp.args.size() >= 3) {
            *AbstractDataProviderType val_type = inferArgType(exp.args[0]);
            *AbstractDataProviderType low_type = inferArgType(exp.args[1]);
            *AbstractDataProviderType high_type = inferArgType(exp.args[2]);
            if (val_type && val_type.getName() != "any") {
                if (low_type && low_type.getName() != "any"
                        && !val_type.isAssignableFrom(low_type)
                        && !low_type.isAssignableFrom(val_type)) {
                    diags += <DpqlDiagnostic>{
                        "severity": "warning",
                        "message": sprintf("Type mismatch in 'between': value is '%s' but lower bound "
                            "is '%s'", val_type.getName(), low_type.getName()),
                        "code": "DPQL-W005",
                        "line": 1,
                        "column": 1,
                        "end_line": 1,
                        "end_column": 1,
                    };
                }
                if (high_type && high_type.getName() != "any"
                        && !val_type.isAssignableFrom(high_type)
                        && !high_type.isAssignableFrom(val_type)) {
                    diags += <DpqlDiagnostic>{
                        "severity": "warning",
                        "message": sprintf("Type mismatch in 'between': value is '%s' but upper bound "
                            "is '%s'", val_type.getName(), high_type.getName()),
                        "code": "DPQL-W005",
                        "line": 1,
                        "column": 1,
                        "end_line": 1,
                        "end_column": 1,
                    };
                }
            }
        }

        # Validate 'in' type compatibility (list elements vs first arg)
        if (exp.exp == DP_SEARCH_OP_IN && exp.args.size() >= 2) {
            *AbstractDataProviderType val_type = inferArgType(exp.args[0]);
            if (val_type && val_type.getName() != "any") {
                for (int i = 1; i < exp.args.size(); ++i) {
                    *AbstractDataProviderType elem_type = inferArgType(exp.args[i]);
                    if (elem_type && elem_type.getName() != "any"
                            && !val_type.isAssignableFrom(elem_type)
                            && !elem_type.isAssignableFrom(val_type)) {
                        diags += <DpqlDiagnostic>{
                            "severity": "warning",
                            "message": sprintf("Type mismatch in 'in': value is '%s' but element %d "
                                "is '%s'", val_type.getName(), i, elem_type.getName()),
                            "code": "DPQL-W005",
                            "line": 1,
                            "column": 1,
                            "end_line": 1,
                            "end_column": 1,
                        };
                    }
                }
            }
        }
    }

    #! Returns True if an error ended the work of the thread, so that it says nothing about the text
    /** The thread was cancelled, its Program was interrupted, or a limit of a sandbox was reached.  A stack that is too
        small for the nesting of the text is an error of the text.
    */
    private:internal static bool isWorkEnded(string err) {
        return err != "STACK-LIMIT-EXCEEDED" && AbstractDataProviderType::isCheckEnded(err);
    }

    #! Returns True if at end of input (ignoring whitespace)
    private bool atEnd() {
        return next_tok ? next_tok.type == DPQL_TOK_EOF : tokenizer.atEnd();
    }

    #! Peeks at the next non-whitespace token
    private hash<DpqlTokenInfo> peek() {
        if (!next_tok) {
            on_error read_failed = True;
            next_tok = tokenizer.peek();
        }
        line = next_tok.line;
        column = next_tok.column;
        return next_tok;
    }

    #! Gets the next non-whitespace token
    private hash<DpqlTokenInfo> nextToken() {
        hash<DpqlTokenInfo> tok = readToken();
        line = tok.line;
        column = tok.column;
        if (tok.type != DPQL_TOK_WHITESPACE && tok.type != DPQL_TOK_NEWLINE && tok.type != DPQL_TOK_EOF) {
            last_tok = tok;
        }
        return tok;
    }

    #! Reads the next token of the text and keeps it for the result
    private hash<DpqlTokenInfo> readToken() {
        on_error read_failed = True;
        remove next_tok;
        whitespace_skipped = False;
        hash<DpqlTokenInfo> tok = tokenizer.next();
        if (tok.type != DPQL_TOK_EOF) {
            tokens += tok;
        }
        return tok;
    }

    #! Skips whitespace tokens
    private skipWhitespace() {
        if (whitespace_skipped) {
            return;
        }
        on_error read_failed = True;
        while (!atEnd()) {
            if (!next_tok) {
                next_tok = tokenizer.peek();
            }
            if (next_tok.type != DPQL_TOK_WHITESPACE && next_tok.type != DPQL_TOK_NEWLINE) {
                break;
            }
            readToken();
        }
        whitespace_skipped = True;
    }

    #! Adds an error diagnostic
    private addError(string message, string code, hash<DpqlTokenInfo> tok) {
        errors += <DpqlDiagnostic>{
            "severity": "error",
            "message": message,
            "code": code,
            "line": tok.line,
            "column": tok.column,
            "end_line": tok.end_line,
            "end_column": tok.end_column,
        };
    }

    #! Returns what a diagnostic says of a token that follows a complete expression
    /** @param tok the token after the expression

        @return the message, which says how to make the text valid

        @since %DataProvider 3.11
    */
    private static string getTrailingTokenMessage(hash<DpqlTokenInfo> tok) {
        switch (tok.type) {
            case DPQL_TOK_RPAREN:
                return "This ')' has no '(' to close: remove it.";
            case DPQL_TOK_RBRACKET:
                return "This ']' has no '[' to close: remove it.";
            case DPQL_TOK_RBRACE:
                return "This '}' has no '{' to close: remove it.";
            case DPQL_TOK_COMMA:
                return "A ',' separates the values of a function or a list, and there's none here: remove it.";
            case DPQL_TOK_IDENTIFIER:
                switch (tok.value.lwr()) {
                    case "and":
                        return "Use && to join two conditions: 'and' only joins the two bounds of between.";
                    case "or":
                        return "Use || to join two conditions: 'or' isn't an operator.";
                    case "not":
                        return "'not' goes before in or between, as in @status not in (\"closed\", \"lost\").";
                }
                break;
        }
        return "Something follows a complete value here: join them with an operator, such as +, == or &&.";
    }

    #! Returns what a diagnostic says of a value that is missing at the end of the text
    /** @return the message, which names the last token read, after which the value is missing

        @since %DataProvider 3.11
    */
    private string getMissingValueMessage() {
        return last_tok
            ? sprintf("Something is missing at the end: a value after '%s'.", last_tok.value)
            : "Something is missing at the end: a value.";
    }

    #! Adds a warning diagnostic from a token
    private addWarning(string message, string code, hash<DpqlTokenInfo> tok) {
        errors += <DpqlDiagnostic>{
            "severity": "warning",
            "message": message,
            "code": code,
            "line": tok.line,
            "column": tok.column,
            "end_line": tok.end_line,
            "end_column": tok.end_column,
        };
    }

    #! Adds an error diagnostic with explicit position
    private addError(string message, string code, int start_line, int start_col,
            int end_line, int end_col) {
        errors += <DpqlDiagnostic>{
            "severity": "error",
            "message": message,
            "code": code,
            "line": start_line,
            "column": start_col,
            "end_line": end_line,
            "end_column": end_col,
        };
    }

    #! Expects a specific token type and returns it
    /** @param token_type the token type expected
        @param description the token expected, as a diagnostic names it
        @param end_message what a diagnostic says when the text ends where the token is expected; by default, that
        the token is missing at the end
        @param other_message what a diagnostic says when another token is where the token is expected; by default,
        that the token is missing before it

        @return the token
    */
    private hash<DpqlTokenInfo> expect(int token_type, string description, *string end_message,
            *string other_message) {
        skipWhitespace();
        if (atEnd()) {
            addError(end_message ?? sprintf("Something is missing at the end: %s.", description),
                "DPQL-E001", line, column, line, column);
            throw "DPQL-PARSE-ERROR", "Unexpected end of input";
        }
        hash<DpqlTokenInfo> tok = nextToken();
        if (tok.type != token_type) {
            # a token that the tokenizer could not read has been reported by it
            if (tok.type != DPQL_TOK_ERROR) {
                addError(other_message ?? sprintf("Something is missing before '%s': %s.", tok.value, description),
                    "DPQL-E001", tok);
            }
            throw "DPQL-PARSE-ERROR", sprintf("Expected %s", description);
        }
        return tok;
    }

    #! Expects the \c ')' that closes a \c '(' and returns it
    /** @param kind what the parentheses hold: one of the \c DpqlParen* constants, which say what a diagnostic says
        when something else is where the \c ')' is expected

        @return the token

        @since %DataProvider 3.11
    */
    private hash<DpqlTokenInfo> expectClosingParen(string kind) {
        skipWhitespace();
        if (atEnd()) {
            addError("Something is missing at the end: a ')' to close the '('.", "DPQL-E001", line, column, line,
                column);
            throw "DPQL-PARSE-ERROR", "Unexpected end of input";
        }
        hash<DpqlTokenInfo> tok = nextToken();
        if (tok.type == DPQL_TOK_RPAREN) {
            return tok;
        }
        # a token that the tokenizer could not read has been reported by it
        if (tok.type != DPQL_TOK_ERROR) {
            string msg;
            switch (kind) {
                case DpqlParenCall:
                case DpqlParenList:
                    msg = "Something follows a complete value here: separate the values with ',', or close the '(' "
                        "with ')'.";
                    break;
                case DpqlParenExists:
                    msg = "'exists' takes one field in its parentheses: close the '(' with ')' after the field.";
                    break;
                default:
                    msg = tok.type == DPQL_TOK_COMMA
                        ? "A ',' here separates the values of a list: close the list with ')' after its last value, "
                            "such as (1, 2)."
                        : "Something follows a complete value here: join them with an operator, or close the '(' "
                            "with ')'.";
            }
            addError(msg, "DPQL-E001", tok);
        }
        throw "DPQL-PARSE-ERROR", "Expected ')'";
    }

    #! Counts a call or a pair of parentheses that is entered; the caller counts its end
    /** @throw DPQL-PARSE-ERROR there are too many (@ref DpqlMaxExpressionLevels); the error has been added

        @since %DataProvider 3.51
    */
    private enterNesting() {
        if (nesting >= DpqlMaxExpressionLevels) {
            throwTooManyLevels();
        }
        ++nesting;
    }

    #! Counts a negation, a prefix operator or a wildcard whose operand is read next; the caller counts its end
    /** @throw DPQL-PARSE-ERROR there are too many (@ref DpqlMaxExpressionLevels); the error has been added

        @since %DataProvider 3.51
    */
    private enterOperator() {
        if (operator_nesting >= DpqlMaxExpressionLevels) {
            throwTooManyLevels();
        }
        ++operator_nesting;
    }

    #! Counts the level of an expression that is made of the operands read
    /** @throw DPQL-PARSE-ERROR there are too many (@ref DpqlMaxExpressionLevels); the error has been added

        @since %DataProvider 3.51
    */
    private addLevel() {
        if (levels >= DpqlMaxExpressionLevels) {
            throwTooManyLevels();
        }
        ++levels;
    }

    #! Adds and throws the error for an expression with too many levels
    /** @since %DataProvider 3.51
    */
    private throwTooManyLevels() {
        if (last_tok) {
            addError(DpqlTooManyLevelsMessage, "DPQL-E015", last_tok);
        } else {
            addError(DpqlTooManyLevelsMessage, "DPQL-E015", line, column, line, column);
        }
        throw "DPQL-PARSE-ERROR", DpqlTooManyLevelsMessage;
    }

    #! Returns True if an expression has more levels or places than allowed
    /** @param exp the expression (see @ref getLevelProblem())

        @return True if there are more than @ref DpqlMaxExpressionLevels expressions inside each other, more than
        @ref DpqlMaxValueLevels with the lists and hashes inside each other in an argument, or more than
        @ref DpqlMaxPlaces places

        @since %DataProvider 3.51
    */
    static bool hasTooManyLevels(auto exp) {
        return exists DpqlParser::getLevelProblem(exp);
    }

    #! Returns what is wrong with an expression that has too many levels or places, or @ref nothing
    /** This method doesn't call itself, so that it needs no stack for the levels.

        @param exp the expression: a typed one or a hash in the JSON / YAML format, or a list or another hash, which is
        read in the same way; any other value has no levels.  The expressions in a list argument count as well, and so
        do a list in a list, a hash that is no expression, and what is in such a hash
        @param max_places the number of places that the caller accepts, if lower than @ref DpqlMaxPlaces (see
        @ref dpql_places_lower)

        @return a text that names the limit if there are more than @ref DpqlMaxExpressionLevels expressions inside each
        other, more than @ref DpqlMaxValueLevels with the lists and hashes inside each other in an argument, or more
        than @ref DpqlMaxPlaces places or than \a max_places

        @since %DataProvider 3.69
        @since %DataProvider 3.71 \a max_places
    */
    static *string getLevelProblem(auto exp, *int max_places) {
        int places = 0;
        return DpqlParser::addPlaces(exp, \places, max_places);
    }

    #! Returns what is wrong with an expression or a value, and adds its places to those that are already counted
    /** Use this method instead of @ref getLevelProblem() if one expression or condition is read in parts, so that the
        limit applies to all of them together.

        @param exp the expression or the value (see @ref getLevelProblem())
        @param places the number of places that have been counted; those of \a exp are added
        @param max_places the number of places that the caller accepts for all parts together, if lower than
        @ref DpqlMaxPlaces (see @ref dpql_places_lower)

        @return a text that names the limit, or @ref nothing (see @ref getLevelProblem())

        @since %DataProvider 3.71
    */
    static *string addPlaces(auto exp, reference<int> places, *int max_places) {
        int max = exists max_places && max_places < DpqlMaxPlaces ? max_places : DpqlMaxPlaces;
        int count = places + 1;
        # a value that is no list or hash is not read below
        if (count > max) {
            return DpqlParser::getPlacesProblem(count, max);
        }
        # the values that are still to be read, and the level of each. The last one is read first, so that the lists
        # never have more than the arguments of one expression on each level. If each level were read as a whole, they
        # would double with each level that has the same expression twice, as aliases in YAML can give it. Such an
        # expression is read once for each of its places: two values can't be known as the same one without comparing
        # them; the limit for the places ends this
        list<auto> nodes = ();
        list<int> node_levels = ();
        if (exp.typeCode() == NT_HASH) {
            if (*list<auto> wrapped = DpqlParser::getWrappedValue(exp)) {
                exp = wrapped[0];
            }
            push nodes, exp;
            push node_levels, 1;
        } else if (exp.typeCode() == NT_LIST) {
            push nodes, exp;
            push node_levels, 0;
        }
        while (nodes) {
            auto node = pop nodes;
            int level = pop node_levels;
            # an argument that is not in a list is accepted in the JSON / YAML format
            bool in_list = node.typeCode() == NT_LIST;
            bool is_exp = !in_list && DpqlParser::isExpressionHash(node);
            if (level > DpqlMaxExpressionLevels) {
                # lists and hashes of values may have more; an expression in them is refused when it is read
                if (is_exp) {
                    return DpqlTooManyLevelsMessage;
                }
                if (level > DpqlMaxValueLevels) {
                    return DpqlTooManyValueLevelsMessage;
                }
            }
            auto values = node;
            if (is_exp) {
                values = node.args;
                # other keys of an expression are not used, but an error can show them
                if (!(node instanceof hash<DataProviderExpression>)
                    && (node.size() > 1 + node.hasKey("args") || node.exp.typeCode() != NT_STRING)) {
                    hash<auto> others = node - "args";
                    push nodes, others.values();
                    push node_levels, level;
                }
            } else if (!in_list) {
                if (node.typeCode() != NT_HASH) {
                    # the value in a "value" hash
                    continue;
                }
                values = node.values();
            }
            # added before anything of it is read
            count += values.typeCode() == NT_LIST ? values.size() : exists values;
            if (count > max) {
                return DpqlParser::getPlacesProblem(count, max);
            }
            foreach auto arg in (values) {
                # most values in a long list are neither: only their type is read
                int type = arg.typeCode();
                if (type == NT_HASH) {
                    if (is_exp) {
                        if (arg instanceof hash<DataProviderFieldReference>) {
                            continue;
                        }
                        # the hash that only marks a value in the JSON / YAML format has no level and no place
                        if (*list<auto> wrapped = DpqlParser::getWrappedValue(arg)) {
                            arg = wrapped[0];
                            type = arg.typeCode();
                            if (type == NT_LIST) {
                                push nodes, arg;
                                push node_levels, level;
                                continue;
                            }
                            if (type != NT_HASH) {
                                continue;
                            }
                        }
                    }
                    push nodes, arg;
                    push node_levels, level + 1;
                } else if (type == NT_LIST) {
                    # a list argument has no level of its own; those of its expressions are below the one that has the
                    # list. A list in a list or in another hash has one, as brackets in a DPQL text have
                    push nodes, arg;
                    push node_levels, is_exp ? level : level + 1;
                }
            }
        }
        places = count;
    }

    #! Returns the text for too many places
    /** @param count the places that were counted until the limit was passed
        @param max the limit
    */
    private static string getPlacesProblem(int count, int max) {
        return max == DpqlMaxPlaces
            ? DpqlTooManyPlacesMessage
            : sprintf("This expression or condition is too large: at most %d values, lists, hashes and expressions are "
                "accepted here, and there are at least %d; what is in several places counts once for each of them.",
                max, count);
    }

    #! Returns a list with the value of a hash that only marks it as a value in the JSON / YAML format, or @ref nothing
    private static *list<auto> getWrappedValue(hash<auto> h) {
        if (h.size() == 1 && h.hasKey("value")) {
            return (h."value",);
        }
    }

    #! Throws an exception if an expression has more levels or places than allowed
    /** @param err the exception code
        @param exp the expression (see @ref getLevelProblem())
        @param max_places the number of places that the caller accepts, if lower than @ref DpqlMaxPlaces (see
        @ref dpql_places_lower)

        @since %DataProvider 3.51
        @since %DataProvider 3.71 \a max_places
    */
    static checkLevels(string err, auto exp, *int max_places) {
        if (*string problem = DpqlParser::getLevelProblem(exp, max_places)) {
            throw err, problem;
        }
    }

    #! Returns the diagnostic for an expression with too many levels, which has no position in a text
    /** @since %DataProvider 3.51
    */
    private static hash<DpqlDiagnostic> getTooManyLevelsDiagnostic(string message) {
        return <DpqlDiagnostic>{
            "severity": "error",
            "message": message,
            "code": "DPQL-E015",
            "line": 1,
            "column": 1,
            "end_line": 1,
            "end_column": 1,
        };
    }

    #! Returns True if a value is an expression, also one in the JSON / YAML format
    private static bool isExpressionHash(auto value) {
        return value instanceof hash<DataProviderExpression> || (value.typeCode() == NT_HASH && value.hasKey("exp"));
    }

    #! Reads the first value of an expression, which is all of it if no operator follows
    /** Most operands are a single value: a field, a literal, a call, or a group. They do not go through the methods
        for the operators, each of which would only call the next one, so that a level of calls, groups, or prefix
        operators inside each other needs only a small part of the stack. If an operator follows, or if the
        expression starts with one, the methods for the operators read the expression; parseValue() then returns the
        value that has been read here to them as their first one.

        @param value the value of the expression if the return value is True

        @return True if the value is the complete expression, False if the expression must still be read

        @since %DataProvider 3.51
    */
    private bool parseFirstValue(reference<auto> value) {
        skipWhitespace();
        if (atEnd() || peek().type == DPQL_TOK_OP_NOT) {
            return False;
        }
        int outer_levels = levels;
        levels = 0;
        auto rv = parseValue();
        skipWhitespace();
        if (atEnd() || DpqlOperandEndTokens{peek().type}) {
            levels = max(levels, outer_levels);
            value = rv;
            return True;
        }
        first_value = rv;
        first_levels = levels;
        has_first_value = True;
        levels = outer_levels;
        return False;
    }

    #! Parses or_expr: and_expr { "||" and_expr }
    private auto parseOrExpr() {
        auto value;
        if (parseFirstValue(\value)) {
            return value;
        }
        int outer_levels = levels;
        levels = 0;
        auto left = parseAndExpr();
        skipWhitespace();

        # Use list<auto!> to prevent runtime type narrowing — args can hold mixed types
        # (expressions, field references, bare values)
        list<auto!> args = (left,);
        while (!atEnd()) {
            hash<DpqlTokenInfo> tok = peek();
            if (tok.type != DPQL_TOK_OP_OR) {
                break;
            }
            nextToken();  # consume ||
            skipWhitespace();
            # push, so that a list literal operand stays one operand
            push args, parseAndExpr();
            skipWhitespace();
        }

        if (args.size() == 1) {
            # Return single value/expression as-is
            # Field references, expressions, and bare values are all returned unchanged
            levels = max(levels, outer_levels);
            return args[0];
        }

        addLevel();
        levels = max(levels, outer_levels);
        return <DataProviderExpression>{
            "exp": DP_OP_OR,
            "args": args,
        };
    }

    #! Parses and_expr: unary_expr { "&&" unary_expr }
    private auto parseAndExpr() {
        int outer_levels = levels;
        levels = 0;
        auto left = parseUnaryExpr();
        skipWhitespace();

        # Use list<auto!> to prevent runtime type narrowing — args can hold mixed types
        # (expressions, field references, bare values)
        list<auto!> args = (left,);
        while (!atEnd()) {
            hash<DpqlTokenInfo> tok = peek();
            if (tok.type != DPQL_TOK_OP_AND) {
                break;
            }
            nextToken();  # consume &&
            skipWhitespace();
            # push, so that a list literal operand stays one operand
            push args, parseUnaryExpr();
            skipWhitespace();
        }

        if (args.size() == 1) {
            levels = max(levels, outer_levels);
            return args[0];
        }

        addLevel();
        levels = max(levels, outer_levels);
        return <DataProviderExpression>{
            "exp": DP_OP_AND,
            "args": args,
        };
    }

    #! Parses unary_expr: "!" unary_expr | primary_expr
    private auto parseUnaryExpr() {
        if (has_first_value) {
            return parsePrimaryExpr();
        }
        skipWhitespace();
        if (atEnd()) {
            addError(getMissingValueMessage(), "DPQL-E001", line, column, line, column);
            throw "DPQL-PARSE-ERROR", "Unexpected end of input";
        }

        hash<DpqlTokenInfo> tok = peek();
        if (tok.type == DPQL_TOK_OP_NOT) {
            nextToken();  # consume !
            skipWhitespace();
            enterOperator();
            int outer_levels = levels;
            levels = 0;
            auto operand = parseUnaryExpr();
            addLevel();
            levels = max(levels, outer_levels);
            --operator_nesting;
            return <DataProviderExpression>{
                "exp": DP_SEARCH_OP_NOT,
                "args": (operand,),
            };
        }

        return parsePrimaryExpr();
    }

    #! Parses primary_expr: comparison (which handles values, function calls, subexpressions)
    private auto parsePrimaryExpr() {
        skipWhitespace();
        if (!has_first_value) {
            if (atEnd()) {
                addError(getMissingValueMessage(), "DPQL-E001", line, column, line, column);
                throw "DPQL-PARSE-ERROR", "Unexpected end of input";
            }
            auto value;
            if (parseFirstValue(\value)) {
                return value;
            }
        }

        # parseComparison handles all primary expression types via parseValue
        int outer_levels = levels;
        levels = 0;
        auto rv = parseComparison();
        levels = max(levels, outer_levels);
        return rv;
    }

    #! Parses additive_expr: multiplicative_expr { ("+" | "-") multiplicative_expr }
    private auto parseAdditiveExpr() {
        int outer_levels = levels;
        levels = 0;
        # list<auto!> prevents runtime type narrowing, as the operands can have mixed types
        list<auto!> args = (parseMultiplicativeExpr(),);
        skipWhitespace();

        string chain_op = "";
        while (!atEnd()) {
            hash<DpqlTokenInfo> tok = peek();
            string op;
            if (tok.type == DPQL_TOK_OP_PLUS) {
                op = DP_OP_PLUS;
            } else if (tok.type == DPQL_TOK_OP_MINUS) {
                op = DP_OP_MINUS;
            } else {
                break;
            }
            nextToken();
            skipWhitespace();
            args = getChainArguments(chain_op, op, args);
            chain_op = op;
            # push, so that a list literal operand stays one operand
            push args, parseMultiplicativeExpr();
            skipWhitespace();
        }
        auto rv = getChainExpression(chain_op, args);
        levels = max(levels, outer_levels);
        return rv;
    }

    #! Returns the arguments that another operand of a chain of binary operators is added to
    /** A chain is evaluated from left to right. The next operand is one more argument of the same operator if the
        operator takes any number of arguments (@ref DpqlChainOperators), so that <tt>a + b + c</tt> is one expression
        with three arguments; otherwise the operands read so far are the first argument.

        @param chain_op the operator of the operands read so far
        @param op the operator before the next operand
        @param args the operands read so far

        @return the arguments

        @since %DataProvider 3.51
    */
    private list<auto!> getChainArguments(string chain_op, string op, list<auto!> args) {
        if (args.size() == 1 || (op == chain_op && DpqlChainOperators{op})) {
            return args;
        }
        list<auto!> rv = (getChainExpression(chain_op, args),);
        return rv;
    }

    #! Returns the expression for the operands of a binary operator, or the only operand
    /** @since %DataProvider 3.51
    */
    private auto getChainExpression(string op, list<auto!> args) {
        if (args.size() == 1) {
            return args[0];
        }
        addLevel();
        return <DataProviderExpression>{
            "exp": op,
            "args": args,
        };
    }

    #! Parses multiplicative_expr: value { ("*" | "/" | "%") value }
    private auto parseMultiplicativeExpr() {
        int outer_levels = levels;
        levels = 0;
        # list<auto!> prevents runtime type narrowing, as the operands can have mixed types
        list<auto!> args = (parseValue(),);
        skipWhitespace();

        string chain_op = "";
        while (!atEnd()) {
            hash<DpqlTokenInfo> tok = peek();
            string op;
            if (tok.type == DPQL_TOK_OP_MULTIPLY) {
                op = DP_OP_MULT;
            } else if (tok.type == DPQL_TOK_OP_DIVIDE) {
                op = DP_OP_DIV;
            } else if (tok.type == DPQL_TOK_OP_MOD) {
                op = DP_OP_MOD;
            } else {
                break;
            }
            nextToken();
            skipWhitespace();
            args = getChainArguments(chain_op, op, args);
            chain_op = op;
            # push, so that a list literal operand stays one operand
            push args, parseValue();
            skipWhitespace();
        }
        auto rv = getChainExpression(chain_op, args);
        levels = max(levels, outer_levels);
        return rv;
    }

    #! Parses a comparison expression
    private auto parseComparison() {
        auto left = parseAdditiveExpr();
        skipWhitespace();

        if (atEnd()) {
            return left;
        }

        hash<DpqlTokenInfo> tok = peek();

        # Check for comparison operators
        if (*string sign_op = DpqlComparisonSigns{tok.type}) {
            nextToken();
            skipWhitespace();
            auto right = parseAdditiveExpr();
            addLevel();
            return <DataProviderExpression>{
                "exp": sign_op,
                "args": (left, right),
            };
        }

        switch (tok.type) {
            case DPQL_TOK_OP_REGEX:
                nextToken();  # consume =~
                skipWhitespace();
                return parseRegexExpr(left, DP_OP_REGEX_MATCH, "=~");

            case DPQL_TOK_OP_NMATCH:
                nextToken();  # consume !~
                skipWhitespace();
                return parseRegexExpr(left, DP_OP_REGEX_NMATCH, "!~");

            case DPQL_TOK_IDENTIFIER: {
                string kw = tok.value.lwr();
                if (kw == "between" || kw == "in"
                        || (kw == "not" && tokenizer.peekAheadSkipWhitespace() == "in")
                        || (kw == "not" && tokenizer.peekAheadSkipWhitespace() == "between")) {
                    # Handle "not in" and "not between" keyword pairs
                    bool negated = kw == "not";
                    if (negated) {
                        nextToken();  # consume 'not'
                        skipWhitespace();
                        kw = peek().value.lwr();
                    }
                    if (kw == "in") {
                        nextToken();  # consume 'in'
                        skipWhitespace();
                        list<auto> values = ();
                        if (!atEnd() && peek().type == DPQL_TOK_LIST) {
                            auto parsed = parseStructuredLiteral();
                            if (parsed.typeCode() != NT_LIST) {
                                addError("'in' needs its values in parentheses, such as in (1, 2).", "DPQL-E013",
                                    line, column, line, column);
                                throw "DPQL-PARSE-ERROR", "Expected list literal";
                            }
                            values = parsed;
                        } else {
                            expect(DPQL_TOK_LPAREN, "'('",
                                "Something is missing at the end: the values after 'in', in parentheses, such as "
                                    "in (1, 2).",
                                "'in' needs its values in parentheses, such as in (1, 2).");
                            skipWhitespace();
                            values = parseValueList();
                            skipWhitespace();
                            expectClosingParen(DpqlParenList);
                        }
                        addLevel();
                        return <DataProviderExpression>{
                            "exp": negated ? DP_OP_NOT_IN : DP_SEARCH_OP_IN,
                            "args": (left,) + values,
                        };
                    }
                    if (kw == "between") {
                        nextToken();  # consume 'between'
                        checkBetweenBound();
                        auto low = parseAdditiveExpr();
                        skipWhitespace();
                        hash<DpqlTokenInfo> and_tok = peek();
                        if (and_tok.type != DPQL_TOK_IDENTIFIER || and_tok.value.lwr() != "and") {
                            addError("'between' needs 'and' between its two bounds, as in @age between 18 and 65.",
                                "DPQL-E001", and_tok);
                            throw "DPQL-PARSE-ERROR", "Expected 'and'";
                        }
                        nextToken();  # consume 'and'
                        checkBetweenBound();
                        auto high = parseAdditiveExpr();
                        addLevel();
                        if (negated) {
                            addLevel();
                            return <DataProviderExpression>{
                                "exp": DP_SEARCH_OP_NOT,
                                "args": (<DataProviderExpression>{
                                    "exp": DP_SEARCH_OP_BETWEEN,
                                    "args": (left, low, high),
                                },),
                            };
                        }
                        return <DataProviderExpression>{
                            "exp": DP_SEARCH_OP_BETWEEN,
                            "args": (left, low, high),
                        };
                    }
                }
                # Check for provider-specific infix comparison operators (e.g. "like")
                *string exp_name = symbol_to_name{kw};
                if (exp_name && expressions{exp_name}) {
                    hash<DataProviderExpressionInfo> info = expressions{exp_name};
                    if (DpqlParser::isInfixOperator(info)) {
                        nextToken();  # consume the operator keyword
                        skipWhitespace();
                        *hash<DpqlTokenInfo> list_tok;
                        if (!atEnd() && peek().type == DPQL_TOK_LIST) {
                            list_tok = peek();
                            checkSingleEquals(list_tok);
                            checkInfixList(tok, list_tok, exp_name, info);
                            word_list = {
                                "tok": list_tok,
                                "word": tok.value,
                                "varargs": info.varargs,
                            };
                        }
                        auto right = parseAdditiveExpr();
                        if (list_tok) {
                            *AbstractDataProviderType type = inferArgType(right);
                            if (type && !AbstractDataProvider::isArgTypeCompatible(info.args[1].type, type)) {
                                if (right.typeCode() == NT_HASH && !(right instanceof hash<DataProviderExpression>)) {
                                    addError(sprintf("'%s' takes no hash after it.", tok.value), "DPQL-E013",
                                        list_tok);
                                    throw "DPQL-PARSE-ERROR", "The operator takes no hash";
                                }
                                throwNoInfixList(tok, list_tok, info);
                            }
                        }
                        addLevel();
                        return <DataProviderExpression>{
                            "exp": exp_name,
                            "args": (left, right),
                        };
                    }
                }
                # Not a keyword we recognize here
                break;
            }
        }

        # No operator - return the value as-is
        return left;
    }

    #! Skips the whitespace before a bound of \c between and refuses a list literal as the bound
    /** A list in a group of its own, <tt>((1, 2))</tt>, is not refused, as @ref DpqlSerializer writes a list bound so

        @throw DPQL-PARSE-ERROR a list literal comes next; the error has been added

        @since %DataProvider 3.37
    */
    private checkBetweenBound() {
        skipWhitespace();
        if (!atEnd() && peek().type == DPQL_TOK_LIST) {
            checkSingleEquals(peek());
            addError("Each bound of 'between' is one value, not a list, as in @age between 18 and 65.", "DPQL-E013",
                peek());
            throw "DPQL-PARSE-ERROR", "A list is not a bound of 'between'";
        }
    }

    #! Refuses a comparison in parentheses with a single \c "=", which is read as a list literal
    /** Only a field reference or a function call before the \c "=" is a comparison; a name is the key of a hash

        @param list_tok the token of the list literal

        @throw DPQL-PARSE-ERROR the literal is such a comparison; the error has been added

        @since %DataProvider 3.37
    */
    private checkSingleEquals(hash<DpqlTokenInfo> list_tok) {
        *string left = (list_tok.value =~ x/^(\(\s*@"(?:[^"\\]|\\.)*"\s*)=[^=~]/
            ?? list_tok.value =~ x/^(\(\s*@[^,="'()!<>]*)=[^=~]/
            ?? list_tok.value =~ x/^(\(\s*[\p{L}_][\p{L}\p{N}_]*\s*\([^,="']*\)\s*)=[^=~]/u)[0];
        if (left) {
            list<string> lines = left.split("\n");
            int line = list_tok.line + lines.size() - 1;
            int column = lines.last().length() + (lines.size() == 1 ? list_tok.column : 1);
            addError("Use '==' to compare: a single '=' isn't an operator.", "DPQL-E004", line, column,
                line, column + 1);
            throw "DPQL-PARSE-ERROR", "A single '=' is not an operator";
        }
    }

    #! Refuses the list literal after an infix operator word that takes no list there
    /** An operator takes none if the type of its second argument allows neither a list nor a hash (which can be written
        in parentheses as well), if it compares text only, or if it needs more than two arguments, which are written in
        a function call.  The list is refused before it is read, as an error in it does not matter then

        @param op_tok the token of the operator word
        @param list_tok the token of the list literal
        @param name the name of the operator in the expression map
        @param info the definition of the operator

        @throw DPQL-PARSE-ERROR the operator takes no list; the error has been added

        @since %DataProvider 3.37
    */
    private checkInfixList(hash<DpqlTokenInfo> op_tok, hash<DpqlTokenInfo> list_tok, string name,
            hash<DataProviderExpressionInfo> info) {
        int required = AbstractDataProvider::getRequiredArgCount(info);
        if (required > 2) {
            addError(sprintf("'%s' needs %d values, so write all of them in its parentheses: %s(first, second, ...).",
                op_tok.value, required, op_tok.value), "DPQL-E013", list_tok);
            throw "DPQL-PARSE-ERROR", "The operator needs more arguments";
        }
        AbstractDataProviderType type = info.args[1].type;
        # a list of a certain element type is not assignable from any list: the values decide (see the caller)
        if (DpqlTextOperators{name} || (type.hasType() && type.getBaseTypeName() !~ /list|hash/
                && !AbstractDataProvider::isArgTypeCompatible(type, AbstractDataProviderTypeMap."list"))) {
            throwNoInfixList(op_tok, list_tok, info);
        }
    }

    #! Adds the error for a list literal after an infix operator word that takes no list, and throws it
    /** @param op_tok the token of the operator word
        @param list_tok the token of the list literal
        @param info the definition of the operator

        @throw DPQL-PARSE-ERROR always

        @since %DataProvider 3.37
    */
    private throwNoInfixList(hash<DpqlTokenInfo> op_tok, hash<DpqlTokenInfo> list_tok,
            hash<DataProviderExpressionInfo> info) {
        string example = AbstractDataProvider::isArgTypeCompatible(info.args[1].type,
            AbstractDataProviderTypeMap."string") ? sprintf(", as in @name %s \"abc\"", op_tok.value) : "";
        addError(sprintf("'%s' takes one value after it, not a list%s.", op_tok.value, example), "DPQL-E013",
            list_tok);
        throw "DPQL-PARSE-ERROR", "The operator takes no list";
    }

    #! Parses a regex expression after =~ or !~
    /** @param left the left-hand side expression
        @param op_name the canonical expression-map operator name (DP_OP_REGEX_MATCH or DP_OP_REGEX_NMATCH)
        @param op_sym the source-level operator symbol used in diagnostics (\"=~\" or \"!~\")
    */
    private hash<DataProviderExpression> parseRegexExpr(auto left, string op_name, string op_sym) {
        if (atEnd()) {
            addError(sprintf("Something is missing at the end: a pattern after '%s', between slashes, such as /abc/.",
                op_sym), "DPQL-E009", line, column, line, column);
            throw "DPQL-PARSE-ERROR", "Expected regex pattern";
        }

        hash<DpqlTokenInfo> tok = peek();
        if (tok.type != DPQL_TOK_REGEX) {
            # a pattern that the tokenizer could not read has been reported by it
            if (tok.type != DPQL_TOK_ERROR) {
                addError(sprintf("'%s' needs a pattern between slashes after it, such as /abc/.", op_sym),
                    "DPQL-E009", tok);
            }
            throw "DPQL-PARSE-ERROR", "Expected regex pattern";
        }

        nextToken();  # consume regex
        string pattern = tok.value;

        # Parse the regex: /pattern/flags
        # Extract pattern and flags
        if (pattern.size() < 2 || pattern[0] != "/") {
            addError("A pattern is written between slashes, such as /abc/.", "DPQL-E009", tok);
            throw "DPQL-PARSE-ERROR", "Invalid regex pattern";
        }

        int last_slash = rindex(pattern, "/");
        if (last_slash <= 0) {
            addError("A pattern is written between slashes, such as /abc/.", "DPQL-E009", tok);
            throw "DPQL-PARSE-ERROR", "Invalid regex pattern";
        }

        string regex_pattern = unescapeRegexPattern(substr(pattern, 1, last_slash - 1));
        string flags = substr(pattern, last_slash + 1);

        # A text literal and the pattern would infer list<string>, excluding the list of options.
        list<auto!> args = (left, regex_pattern);

        # Collect flags as a list of string flag names for args[2]
        if (flags) {
            list<string> flag_list = ();
            for (int i = 0; i < flags.size(); ++i) {
                string flag = flags[i];
                switch (flag) {
                    case "i":
                    case "s":
                    case "m":
                    case "x":
                    case "u":
                    case "D":
                        flag_list += flag;
                        break;
                    default:
                        addError(sprintf("'%s' isn't a pattern option: the options are i, s, m, x, u and D, after "
                            "the closing '/'.", flag), "DPQL-E009", tok);
                }
            }
            if (flag_list) {
                push args, flag_list;
            }
        }

        addLevel();
        return <DataProviderExpression>{
            "exp": op_name,
            "args": args,
        };
    }

    #! Unescapes DPQL delimiter-escaped forward slashes (`\/` -> `/`) in a scanned regex pattern
    /** All other backslash escape sequences (such as `\\`, <tt>\\d</tt>, `\.`) are kept intact so the AST stores the
        plain regex pattern expected by PCRE and SQL backends and round-trips through @ref DpqlSerializer.
    */
    private string unescapeRegexPattern(string content) {
        if (index(content, "\\/") < 0) {
            return content;
        }
        string result = "";
        bool escaped = False;
        # Iterate by character so multibyte characters after a backslash are kept intact.
        foreach string ch in (content.iterator()) {
            if (escaped) {
                if (ch == "/") {
                    result += "/";
                } else {
                    result += "\\" + ch;
                }
                escaped = False;
            } else if (ch == "\\") {
                escaped = True;
            } else {
                result += ch;
            }
        }
        if (escaped) {
            result += "\\";
        }
        return result;
    }

    #! Parses a value (field ref, literal, function call, or grouped expression)
    private auto parseValue() {
        if (has_first_value) {
            auto rv = remove first_value;
            has_first_value = False;
            levels = max(levels, first_levels);
            return rv;
        }
        skipWhitespace();
        if (atEnd()) {
            addError(getMissingValueMessage(), "DPQL-E001", line, column, line, column);
            throw "DPQL-PARSE-ERROR", "Expected value";
        }

        hash<DpqlTokenInfo> tok = peek();

        switch (tok.type) {
            case DPQL_TOK_FIELD:
                return parseFieldRef();

            case DPQL_TOK_TEMPLATE:
                return parseTemplateRef();

            case DPQL_TOK_STRING:
                return parseStringLiteral();

            case DPQL_TOK_NUMBER:
                return parseNumberLiteral();

            case DPQL_TOK_DATE:
                return parseDateLiteral();

            case DPQL_TOK_BINARY:
                return parseBinaryLiteral();

            case DPQL_TOK_LIST:
            case DPQL_TOK_HASH:
                return parseStructuredLiteral();

            case DPQL_TOK_BOOLEAN:
                nextToken();
                return tok.value.lwr() == "true";

            case DPQL_TOK_NULL:
                nextToken();
                return NOTHING;

            case DPQL_TOK_LPAREN: {
                # Grouped expression; function calls are handled with their identifier
                nextToken();  # consume (
                # a group directly after a prefix operator name is the operator's first argument
                *hash<DpqlTokenInfo> prefix_name_tok;
                if (prefix_op_paren_tok && prefix_op_paren_tok.line == tok.line
                        && prefix_op_paren_tok.column == tok.column) {
                    prefix_name_tok = prefix_op_name_tok;
                }
                remove prefix_op_paren_tok;
                remove prefix_op_name_tok;
                skipWhitespace();
                enterNesting();
                auto exp = parseOrExpr();
                --nesting;
                skipWhitespace();
                if (prefix_name_tok && !atEnd() && peek().type == DPQL_TOK_COMMA) {
                    addError(sprintf("'%s' is written without parentheses around its values, as in %s.",
                        prefix_name_tok.value, getPrefixOperatorExample(prefix_name_tok)), "DPQL-E001",
                        prefix_name_tok);
                    throw "DPQL-PARSE-ERROR", "Invalid operator syntax";
                }
                expectClosingParen(DpqlParenGroup);
                return exp;
            }

            case DPQL_TOK_IDENTIFIER: {
                hash<DpqlTokenInfo> id_tok = nextToken();
                skipWhitespace();
                # "exists" followed by a field reference, also in parentheses, tests the record for the field; it
                # binds tighter than any other operator; otherwise the word keeps its meaning (an unquoted value)
                if (id_tok.value.lwr() == DP_OP_EXISTS && !atEnd()) {
                    if (peek().type == DPQL_TOK_FIELD || peek().type == DPQL_TOK_LPAREN) {
                        return parseExists(id_tok);
                    }
                    # a value after it cannot be an operand of anything else
                    if (DpqlValueStartTokens{peek().type}) {
                        addError(DpqlExistsNeedsFieldMessage, "DPQL-E025",
                            peek());
                        throw "DPQL-PARSE-ERROR", "Expected a field reference";
                    }
                }
                string name = resolveExpressionName(id_tok.value);
                if (isPrefixExpressionOperator(name)) {
                    # a parenthesized first argument is accepted (ex: "map (@x + 1) * 2, @list"), but a
                    # parenthesized argument list is reported as function-call syntax when its comma is reached
                    if (!atEnd() && peek().type == DPQL_TOK_LPAREN) {
                        prefix_op_paren_tok = peek();
                        prefix_op_name_tok = id_tok;
                    }
                    return parsePrefixExpressionOperator(id_tok, name);
                }
                # Check for function call
                if (!atEnd() && peek().type == DPQL_TOK_LPAREN) {
                    return parseFunctionCall(id_tok);
                }
                # Check for keywords that can be values
                string lwr = id_tok.value.lwr();
                if (lwr == "true") {
                    return True;
                }
                if (lwr == "false") {
                    return False;
                }
                if (lwr == "null") {
                    return NOTHING;
                }
                # Treat unquoted identifiers as strings
                return id_tok.value;
            }

            case DPQL_TOK_ERROR:
                # Error token from tokenizer - don't add another error, just throw
                nextToken();  # consume the error token
                throw "DPQL-PARSE-ERROR", "Tokenizer error";

            default:
                addError(sprintf("Something is missing before '%s': a value, such as a field or a template.",
                    tok.value), "DPQL-E001", tok);
                throw "DPQL-PARSE-ERROR", "Unexpected token";
        }
    }

    #! Parses \c exists and its field reference, which can be in parentheses
    /** @param name_tok the \c exists token, which has been read; the next token is a field reference or <tt>(</tt>

        @return the @ref DP_OP_EXISTS expression

        @throw DPQL-PARSE-ERROR the operand is not a field reference with accessors that each read one key or one
        position

        @since DataProvider 3.11
    */
    private hash<DataProviderExpression> parseExists(hash<DpqlTokenInfo> name_tok) {
        bool paren = peek().type == DPQL_TOK_LPAREN;
        if (paren) {
            nextToken();  # consume (
            skipWhitespace();
        }
        if (atEnd() || peek().type != DPQL_TOK_FIELD) {
            addError(DpqlExistsNeedsFieldMessage, "DPQL-E025",
                atEnd() ? name_tok : peek());
            throw "DPQL-PARSE-ERROR", "Expected a field reference";
        }
        hash<DpqlTokenInfo> field_tok = peek();
        int outer_levels = levels;
        levels = 0;
        auto operand = parseFieldRef();
        if (*string issue = dp_exists_operand_issue(operand)) {
            addError("'exists' " + issue + ".", "DPQL-E025", field_tok);
            throw "DPQL-PARSE-ERROR", "Invalid operand of exists";
        }
        if (paren) {
            skipWhitespace();
            expectClosingParen(DpqlParenExists);
        }
        addLevel();
        levels = max(levels, outer_levels);
        return <DataProviderExpression>{
            "exp": DP_OP_EXISTS,
            "args": (operand,),
        };
    }

    #! Parses a field reference with optional accessor chain as expression nodes
    /** Returns a plain DataProviderFieldReference if no accessors follow, or a nested
        expression tree using DP_FUNC_INDEX/DP_FUNC_SLICE/DP_FUNC_KEY operators.
    */
    private auto parseFieldRef() {
        hash<DpqlTokenInfo> tok = nextToken();
        string value = tok.value;

        # Extract field name from @field or @"field"
        if (value.size() <= 1) {
            addError("Invalid field reference", "DPQL-E003", tok);
            throw "DPQL-PARSE-ERROR", "Invalid field reference";
        }
        string field_name = getFieldTokenName(tok);

        auto result = <DataProviderFieldReference>{
            "field": field_name,
        };

        # Parse optional accessor chain, wrapping in expression nodes
        int outer_levels = levels;
        levels = 0;
        auto rv = parseAccessorChain(result);
        levels = max(levels, outer_levels);
        return rv;
    }

    #! Parses a template reference token into a DataProviderTemplateReference hashdecl
    /** Extracts context, value, and optional type assertion from the raw template token text.

        @par Supported forms
        - Simple: \c $context:value
        - Bracketed: \c $context:{value}
        - Type-asserted: \c $context:value::type
        - Fallback: \c $context:A??{$ctx:B}

        @return a DataProviderTemplateReference hashdecl

        @since DataProvider 3.3
    */
    private hash<DataProviderTemplateReference> parseTemplateRef() {
        hash<DpqlTokenInfo> tok = nextToken();
        string raw = tok.value;

        # Strip leading '$'
        string rest = substr(raw, 1);

        # Extract context (up to first ':')
        int colon_pos = index(rest, ":");
        # The tokenizer guarantees ':' exists in a DPQL_TOK_TEMPLATE token (validated by DPQL-E032)
        @assert(colon_pos >= 0);
        string ctx = substr(rest, 0, colon_pos);
        rest = substr(rest, colon_pos + 1);

        string val;

        if (rest[0] == "{") {
            # Bracketed value: find the matching closing '}' the same way the tokenizer did when it ended the token
            # (DpqlTokenizer::scanTemplateRef()): a backslash escapes the next character, and a quoted string ('...'
            # or "...", with backslash escapes inside) is skipped, so a brace in either does not count.  Counting
            # every brace instead closed the value early, truncating values such as {c.a\}b} or {c."x}y"}.
            int depth = 0;
            int close_pos = -1;
            int size = rest.size();
            for (int i = 0; i < size; ++i) {
                string ch = rest[i];
                if (ch == "\\") {
                    # skip the escaped character
                    ++i;
                } else if (ch == '"' || ch == "'") {
                    # skip the quoted string, honoring backslash escapes inside it
                    string quote = ch;
                    for (++i; i < size; ++i) {
                        ch = rest[i];
                        if (ch == "\\") {
                            ++i;
                        } else if (ch == quote) {
                            break;
                        }
                    }
                } else if (ch == "{") {
                    ++depth;
                } else if (ch == "}") {
                    --depth;
                    if (depth == 0) {
                        close_pos = i;
                        break;
                    }
                }
            }

            if (close_pos > 0) {
                # Content between the outermost { and }
                val = substr(rest, 1, close_pos - 1);
            } else {
                # Fallback: no matching '}' found; strip outer braces as best effort
                if (rest.length() > 1 && rest[-1] == "}") {
                    val = substr(rest, 1, rest.length() - 2);
                } else {
                    val = substr(rest, 1);
                }
            }
        } else {
            val = rest;
        }

        return <DataProviderTemplateReference>{
            "tmpl_context": ctx,
            "tmpl_value": val,
            "raw": raw,
        };
    }

    #! Parses accessor chain and wraps the base expression in nested operator nodes
    /** @param base the base value (field reference or expression) to wrap
        @return the base if no accessors, or a nested expression tree
    */
    private auto parseAccessorChain(auto base) {
        auto result = base;

        while (!atEnd()) {
            skipWhitespace();
            if (atEnd()) {
                break;
            }

            hash<DpqlTokenInfo> tok = peek();

            if (tok.type == DPQL_TOK_LBRACKET) {
                # Index or slice accessor: [...], or the list wildcard [*]
                hash<DpqlTokenInfo> lbracket = nextToken();  # consume [
                skipWhitespace();
                if (!atEnd() && peek().type == DPQL_TOK_WILDCARD) {
                    # the wildcard's item expression takes the rest of the accessor chain
                    return parseWildcard(result, lbracket, DP_FUNC_LIST_WILDCARD);
                }
                addLevel();
                result = parseIndexAccessor(result, lbracket);
            } else if (tok.type == DPQL_TOK_LBRACE) {
                # Key accessor: {...}, or the hash wildcard {*}
                hash<DpqlTokenInfo> lbrace = nextToken();  # consume {
                skipWhitespace();
                if (!atEnd() && peek().type == DPQL_TOK_WILDCARD) {
                    # the wildcard's value expression takes the rest of the accessor chain
                    return parseWildcard(result, lbrace, DP_FUNC_HASH_WILDCARD);
                }
                addLevel();
                result = parseKeyAccessor(result, lbrace);
            } else if (tok.type == DPQL_TOK_DOT) {
                # Member access after accessor: .identifier
                nextToken();  # consume .
                skipWhitespace();
                if (atEnd()) {
                    addError(DpqlDotNeedsKeyMessage, "DPQL-E020", tok);
                    throw "DPQL-PARSE-ERROR", "Expected identifier after '.'";
                }
                hash<DpqlTokenInfo> id_tok = peek();
                if (id_tok.type != DPQL_TOK_IDENTIFIER && id_tok.type != DPQL_TOK_FIELD) {
                    addError(DpqlDotNeedsKeyMessage, "DPQL-E020", id_tok);
                    throw "DPQL-PARSE-ERROR", "Expected identifier after '.'";
                }
                # @field or @"field" after the dot is the name of the field
                string member_name = id_tok.type == DPQL_TOK_FIELD ? getFieldTokenKey(id_tok) : id_tok.value;
                nextToken();  # consume identifier
                # Member access is a single-key expression node
                addLevel();
                result = <DataProviderExpression>{
                    "exp": DP_FUNC_KEY,
                    "args": (result, member_name),
                };
            } else {
                # No more accessors
                break;
            }
        }

        return result;
    }

    #! Parses a wildcard accessor (<tt>[*]</tt> or \c {*}) and the accessors after it
    /** The wildcard is \c map written as an accessor: the accessors after it are the expression evaluated for each
        item of the source, which is the expression before the wildcard:
        - <tt>source[*]</tt>: a first step that names a field (<tt>.name</tt>, <tt>.\@name</tt> or a single
          <tt>{&quot;key&quot;}</tt>) is a field reference of the item, as in the body of \c map, with the following
          <tt>.name</tt> steps (<tt>\@orders[*].customer.name</tt> is <tt>map \@customer.name, \@orders</tt>);
          other accessors apply to the item itself (@ref DP_FUNC_WILDCARD_ITEM), and so does a trailing <tt>[*]</tt>
        - <tt>source{*}</tt>: the accessors apply to \c \@value (<tt>\@prices{*}.amount</tt> is
          <tt>map \@value.amount, \@prices</tt>)

        @param source the expression before the wildcard
        @param open_tok the opening bracket or brace, which has been read; the next token is the \c *
        @param op @ref DP_FUNC_LIST_WILDCARD or @ref DP_FUNC_HASH_WILDCARD

        @return the wildcard expression, which takes the rest of the accessor chain

        @since DataProvider 3.10
    */
    private hash<DataProviderExpression> parseWildcard(auto source, hash<DpqlTokenInfo> open_tok, string op) {
        bool list_wildcard = op == DP_FUNC_LIST_WILDCARD;
        string close = list_wildcard ? "]" : "}";
        string code = list_wildcard ? "DPQL-E022" : "DPQL-E024";
        nextToken();  # consume *
        skipWhitespace();
        if (atEnd() || peek().type == DPQL_TOK_EOF) {
            addError(list_wildcard
                    ? "This '[' isn't closed: add a ']' after the '*', as in [*]."
                    : "This '{' isn't closed: add a '}' after the '*', as in {*}.", code,
                open_tok);
            throw "DPQL-PARSE-ERROR", sprintf("Unclosed %s accessor", list_wildcard ? "index" : "key");
        }
        hash<DpqlTokenInfo> tok = peek();
        if (tok.type != (list_wildcard ? DPQL_TOK_RBRACKET : DPQL_TOK_RBRACE)) {
            addError(list_wildcard ? DpqlListWildcardAloneMessage : DpqlHashWildcardAloneMessage, code, tok);
            throw "DPQL-PARSE-ERROR", sprintf("Expected '%s' after '*'", close);
        }
        nextToken();  # consume ] or }

        enterOperator();
        int source_levels = levels;
        levels = 0;
        auto body = list_wildcard
            ? parseListWildcardBody()
            # the accessors after {*} apply to @value, as in the body of map
            : parseWildcardFieldPath("value");
        levels = max(levels, source_levels);
        addLevel();
        --operator_nesting;
        return <DataProviderExpression>{
            "exp": op,
            "args": (source, body),
        };
    }

    #! Parses the accessors after <tt>[*]:</tt> the expression evaluated for each item
    /** @since DataProvider 3.10
    */
    private auto parseListWildcardBody() {
        hash<DataProviderExpression> item = <DataProviderExpression>{
            "exp": DP_FUNC_WILDCARD_ITEM,
            "args": (),
        };
        skipWhitespace();
        if (atEnd()) {
            addLevel();
            return item;
        }
        hash<DpqlTokenInfo> tok = peek();
        if (tok.type == DPQL_TOK_DOT) {
            # a field of the item, as in the body of map: @orders[*].id is map @id, @orders
            nextToken();  # consume .
            skipWhitespace();
            if (atEnd()) {
                addError(DpqlDotNeedsKeyMessage, "DPQL-E020", tok);
                throw "DPQL-PARSE-ERROR", "Expected identifier after '.'";
            }
            hash<DpqlTokenInfo> id_tok = peek();
            if (id_tok.type == DPQL_TOK_IDENTIFIER) {
                nextToken();
                return parseWildcardFieldPath(id_tok.value);
            }
            if (id_tok.type == DPQL_TOK_FIELD) {
                nextToken();
                if (id_tok.value.size() > 1 && id_tok.value[1] == '"') {
                    # a quoted name is one key, as with {"key"}
                    return parseAccessorChain(<DataProviderFieldReference>{
                        "field": AbstractDataProvider::escapeFieldPathKey(getFieldTokenKey(id_tok)),
                    });
                }
                return parseWildcardFieldPath(getFieldTokenName(id_tok));
            }
            addError(DpqlDotNeedsKeyMessage, "DPQL-E020", id_tok);
            throw "DPQL-PARSE-ERROR", "Expected identifier after '.'";
        }
        if (tok.type == DPQL_TOK_LBRACE) {
            hash<DpqlTokenInfo> lbrace = nextToken();  # consume {
            skipWhitespace();
            if (!atEnd() && peek().type == DPQL_TOK_WILDCARD) {
                addLevel();
                return parseWildcard(item, lbrace, DP_FUNC_HASH_WILDCARD);
            }
            hash<DataProviderExpression> key_exp = parseKeyAccessor(item, lbrace);
            if (key_exp.args.size() == 2) {
                # a single key is a field of the item: @orders[*]{"order-id"} is map @"order-id", @orders
                return parseAccessorChain(<DataProviderFieldReference>{
                    "field": AbstractDataProvider::escapeFieldPathKey(key_exp.args[1]),
                });
            }
            # several keys apply to the item itself: the levels of the item and of the accessor
            addLevel();
            addLevel();
            return parseAccessorChain(key_exp);
        }
        # any other accessor applies to the item itself, as does a trailing [*]
        addLevel();
        return parseAccessorChain(item);
    }

    #! Parses the field path that the accessors after a wildcard start with, and the accessors after it
    /** The <tt>.name</tt> steps that follow are part of the field reference, as in <tt>\@customer.name</tt>; the
        accessor chain continues after them.

        @param path the first part of the path

        @since DataProvider 3.10
    */
    private auto parseWildcardFieldPath(string path) {
        while (True) {
            skipWhitespace();
            if (atEnd() || peek().type != DPQL_TOK_DOT) {
                break;
            }
            hash<DpqlTokenInfo> dot = nextToken();  # consume .
            skipWhitespace();
            if (atEnd()) {
                addError(DpqlDotNeedsKeyMessage, "DPQL-E020", dot);
                throw "DPQL-PARSE-ERROR", "Expected identifier after '.'";
            }
            hash<DpqlTokenInfo> id_tok = peek();
            if (id_tok.type == DPQL_TOK_IDENTIFIER) {
                nextToken();
                path += "." + id_tok.value;
                continue;
            }
            if (id_tok.type == DPQL_TOK_FIELD) {
                # member access after a field reference, as in parseAccessorChain()
                nextToken();
                addLevel();
                return parseAccessorChain(<DataProviderExpression>{
                    "exp": DP_FUNC_KEY,
                    "args": (<DataProviderFieldReference>{"field": path}, getFieldTokenKey(id_tok)),
                });
            }
            addError(DpqlDotNeedsKeyMessage, "DPQL-E020", id_tok);
            throw "DPQL-PARSE-ERROR", "Expected identifier after '.'";
        }
        return parseAccessorChain(<DataProviderFieldReference>{"field": path});
    }

    #! Returns the field path of a field token: the text after \c @, or the text between the quotes of
    #! <tt>\@"..."</tt> with its escapes decoded
    /** Dots separate the parts of the path in quoted names as in bare ones; quotes are only for characters that a
        bare name cannot hold.  In a quoted name, <tt>\\&quot;</tt> is a quote, \c \\\\ a backslash, \c \\n, \c \\r and
        \c \\t a line feed, a carriage return and a tab, and \c \\. a dot that is part of a key, which the path
        keeps escaped (<tt>\@&quot;a\\.b&quot;</tt> is the field path <tt>a\\.b</tt>, the key <tt>a.b</tt>); any other escape
        is an error (@ref DPQL_FIELD_NAME_ESCAPES)

        @param tok a @ref DPQL_TOK_FIELD token

        @return the field path

        @throw DPQL-PARSE-ERROR a quoted name has an escape that field names do not have

        @since DataProvider 3.10.1
        @since DataProvider 3.11 an escaped dot is part of a key, and an unknown escape is an error; the backslash of
        an escaped dot was dropped, so it separated the parts of the path, as was the backslash of any unknown escape
    */
    private string getFieldTokenName(hash<DpqlTokenInfo> tok) {
        string value = tok.value;
        if (value.size() > 1 && value[1] == '"') {
            return unescapeFieldName(tok, substr(value, 2, -1), True);
        }
        return substr(value, 1);
    }

    #! Returns the key that a field token names after a dot that follows an accessor
    /** As getFieldTokenName(), but the name is one key, in which an escaped dot is a dot
        (<tt>\@r[0].\@&quot;a\\.b&quot;</tt> and <tt>\@r[0].\@&quot;a.b&quot;</tt> are both the key <tt>a.b</tt>)

        @param tok a @ref DPQL_TOK_FIELD token

        @return the key

        @throw DPQL-PARSE-ERROR a quoted name has an escape that field names do not have

        @since DataProvider 3.11
    */
    private string getFieldTokenKey(hash<DpqlTokenInfo> tok) {
        string value = tok.value;
        if (value.size() > 1 && value[1] == '"') {
            return unescapeFieldName(tok, substr(value, 2, -1), False);
        }
        return substr(value, 1);
    }

    #! Decodes the escapes of a quoted field name
    /** @param tok the field token, for the error
        @param content the text between the quotes
        @param path True to keep an escaped dot escaped, as a field path holds a dot that is part of a key; False to
        decode it to a dot, for a key

        @return the field name

        @throw DPQL-PARSE-ERROR an escape that field names do not have

        @since DataProvider 3.11
    */
    private string unescapeFieldName(hash<DpqlTokenInfo> tok, string content, bool path) {
        if (index(content, "\\") < 0) {
            return content;
        }
        string result = "";
        bool escaped = False;
        foreach string ch in (content.iterator()) {
            if (!escaped) {
                if (ch == "\\") {
                    escaped = True;
                } else {
                    result += ch;
                }
                continue;
            }
            escaped = False;
            switch (ch) {
                case "n":
                    result += "\n";
                    break;
                case "r":
                    result += "\r";
                    break;
                case "t":
                    result += "\t";
                    break;
                case ".":
                    result += path ? "\\." : ".";
                    break;
                case '"':
                case "\\":
                    result += ch;
                    break;
                default:
                    addError(sprintf("Unknown escape '\\%s' in a quoted field name; the escapes are %s", ch,
                        DPQL_FIELD_NAME_ESCAPES), "DPQL-E003", tok);
                    throw "DPQL-PARSE-ERROR", "Unknown escape in a quoted field name";
            }
        }
        if (escaped) {
            addError("A quoted field name cannot end with a backslash", "DPQL-E003", tok);
            throw "DPQL-PARSE-ERROR", "Unknown escape in a quoted field name";
        }
        return result;
    }

    #! Parses index accessor: [n], [n..m], [n,m,p], [n..m,p], [2..], [..5]
    /** @param base the base expression to index into
        @param lbracket the opening bracket, which has been read
        @return a DP_FUNC_INDEX or DP_FUNC_SLICE expression node
    */
    private hash<DataProviderExpression> parseIndexAccessor(auto base, hash<DpqlTokenInfo> lbracket) {
        skipWhitespace();

        list<auto> items = ();
        bool first = True;
        bool closed = False;

        while (True) {
            skipWhitespace();
            hash<DpqlTokenInfo> tok = peek();

            # Check for EOF - unclosed accessor
            if (tok.type == DPQL_TOK_EOF) {
                break;
            }

            if (tok.type == DPQL_TOK_RBRACKET) {
                nextToken();  # consume ]
                closed = True;
                break;
            }

            if (!first) {
                if (tok.type != DPQL_TOK_COMMA) {
                    addError("Separate the positions with ',', or close the '[' with ']'.", "DPQL-E022", tok);
                    throw "DPQL-PARSE-ERROR", "Expected ',' or ']'";
                }
                nextToken();  # consume ,
                skipWhitespace();
                tok = peek();
                # Check for EOF after comma
                if (tok.type == DPQL_TOK_EOF) {
                    break;
                }
            }
            first = False;

            if (tok.type == DPQL_TOK_OP_MULTIPLY || tok.type == DPQL_TOK_WILDCARD) {
                addError(DpqlListWildcardAloneMessage, "DPQL-E022", tok);
                throw "DPQL-PARSE-ERROR", "Wildcard combined with indexes";
            }

            # Parse index item: int or range
            items += parseIndexItem();
        }

        if (!closed) {
            addError("This '[' isn't closed: add a ']' after the position.", "DPQL-E022", lbracket);
            throw "DPQL-PARSE-ERROR", "Unclosed index accessor";
        }

        if (!items) {
            addError("Write a position between the brackets, such as [0], or remove them.", "DPQL-E022", lbracket);
            throw "DPQL-PARSE-ERROR", "Empty index accessor";
        }

        # Determine expression type: INDEX (single int) or SLICE (multiple or range)
        if (items.size() == 1 && items[0].typeCode() == NT_INT) {
            return <DataProviderExpression>{
                "exp": DP_FUNC_INDEX,
                "args": (base, items[0]),
            };
        }

        return <DataProviderExpression>{
            "exp": DP_FUNC_SLICE,
            "args": (base,) + items,
        };
    }

    #! Parses a single index item: integer or range
    private auto parseIndexItem() {
        skipWhitespace();
        hash<DpqlTokenInfo> tok = peek();

        # Check for open-start range: ..n
        if (tok.type == DPQL_TOK_RANGE) {
            nextToken();  # consume ..
            skipWhitespace();
            tok = peek();
            if (tok.type == DPQL_TOK_RBRACKET || tok.type == DPQL_TOK_COMMA) {
                # [..] alone is not allowed
                addError("A range needs a first or a last position, such as [0..2], [2..] or [..2].", "DPQL-E021",
                    tok);
                throw "DPQL-PARSE-ERROR", "Range must have at least one bound";
            }
            int end_idx = parseInteger();
            return <DataProviderRangeSpec>{
                "end": end_idx,
            };
        }

        # Parse first integer
        int start_idx = parseInteger();

        # Check for range continuation: n..m or n..
        skipWhitespace();
        tok = peek();
        if (tok.type == DPQL_TOK_RANGE) {
            nextToken();  # consume ..
            skipWhitespace();
            tok = peek();
            # Check for open-end range: n..
            if (tok.type == DPQL_TOK_RBRACKET || tok.type == DPQL_TOK_COMMA) {
                return <DataProviderRangeSpec>{
                    "start": start_idx,
                };
            }
            # Full range: n..m
            int end_idx = parseInteger();
            return <DataProviderRangeSpec>{
                "start": start_idx,
                "end": end_idx,
            };
        }

        # Single integer
        return start_idx;
    }

    #! Parses an integer, errors if float
    private int parseInteger() {
        hash<DpqlTokenInfo> tok = peek();
        if (tok.type != DPQL_TOK_NUMBER) {
            addError("A position is a whole number, such as [0], [-1] or [1..3].", "DPQL-E022", tok);
            throw "DPQL-PARSE-ERROR", "Expected integer in index";
        }
        nextToken();  # consume number

        string value = tok.value;
        # Check for float
        if (index(value, ".") >= 0) {
            addError(sprintf("A position is a whole number, such as [1], not %s.", tok.value), "DPQL-E023", tok);
            throw "DPQL-PARSE-ERROR", "Index must be integer, not float";
        }
        return value.toInt();
    }

    #! Parses key accessor: {key}, {"key"}, {key1, key2}
    /** @param base the base expression to apply key access to
        @param lbrace the opening brace, which has been read
        @return a DP_FUNC_KEY expression node
    */
    private hash<DataProviderExpression> parseKeyAccessor(auto base, hash<DpqlTokenInfo> lbrace) {
        skipWhitespace();

        list<string> key_list = ();
        bool first = True;
        bool closed = False;

        while (True) {
            skipWhitespace();
            hash<DpqlTokenInfo> tok = peek();

            # Check for EOF - unclosed accessor
            if (tok.type == DPQL_TOK_EOF) {
                break;
            }

            if (tok.type == DPQL_TOK_RBRACE) {
                nextToken();  # consume }
                closed = True;
                break;
            }

            if (!first) {
                if (tok.type != DPQL_TOK_COMMA) {
                    addError("Separate the keys with ',', or close the '{' with '}'.", "DPQL-E024", tok);
                    throw "DPQL-PARSE-ERROR", "Expected ',' or '}'";
                }
                nextToken();  # consume ,
                skipWhitespace();
                tok = peek();
                # Check for EOF after comma
                if (tok.type == DPQL_TOK_EOF) {
                    break;
                }
            }
            first = False;

            if (tok.type == DPQL_TOK_OP_MULTIPLY || tok.type == DPQL_TOK_WILDCARD) {
                addError(DpqlHashWildcardAloneMessage, "DPQL-E024", tok);
                throw "DPQL-PARSE-ERROR", "Wildcard combined with keys";
            }

            key_list += parseKeyName();
        }

        if (!closed) {
            addError("This '{' isn't closed: add a '}' after the key.", "DPQL-E024", lbrace);
            throw "DPQL-PARSE-ERROR", "Unclosed key accessor";
        }

        if (!key_list) {
            addError("Write a key between the braces, such as {name}, or remove them.", "DPQL-E024", lbrace);
            throw "DPQL-PARSE-ERROR", "Empty key accessor";
        }

        return <DataProviderExpression>{
            "exp": DP_FUNC_KEY,
            "args": (base,) + key_list,
        };
    }

    #! Parses a key name: identifier or string literal
    private string parseKeyName() {
        hash<DpqlTokenInfo> tok = peek();

        if (tok.type == DPQL_TOK_STRING) {
            return parseStringLiteral();
        }

        if (tok.type == DPQL_TOK_IDENTIFIER) {
            nextToken();
            return tok.value;
        }

        if (tok.type == DPQL_TOK_NUMBER) {
            # Allow numeric keys
            nextToken();
            return tok.value;
        }

        addError("A key is a name, or text in quotes, such as {name} or {\"order id\"}.", "DPQL-E024", tok);
        throw "DPQL-PARSE-ERROR", "Expected key name";
    }

    #! Parses a string literal
    private string parseStringLiteral() {
        hash<DpqlTokenInfo> tok = nextToken();
        string value = tok.value;

        # substr() counts characters; exclude the final quote without using a byte count.
        string content = substr(value, 1, -1);
        return unescapeString(content);
    }

    #! Unescapes a string by processing escape sequences
    /** Handles \\n, \\r, \\t, \\\\, \\', \\&quot; and passes through other backslash sequences
    */
    private string unescapeString(string content) {
        if (index(content, "\\") < 0) {
            return content;
        }
        string result = "";
        bool escaped = False;
        # Iterate by character once, including multibyte characters after a backslash.
        foreach string ch in (content.iterator()) {
            if (escaped) {
                switch (ch) {
                    case "n":
                        result += "\n";
                        break;
                    case "r":
                        result += "\r";
                        break;
                    case "t":
                        result += "\t";
                        break;
                    default:
                        result += ch;
                }
                escaped = False;
            } else if (ch == "\\") {
                escaped = True;
            } else {
                result += ch;
            }
        }
        if (escaped) {
            result += "\\";
        }
        return result;
    }

    #! Parses a numeric literal
    private auto parseNumberLiteral() {
        hash<DpqlTokenInfo> tok = nextToken();
        string value = tok.value;

        # Determine if float or int
        if (index(value, ".") >= 0 || index(value, "e") >= 0 || index(value, "E") >= 0) {
            return value.toFloat();
        }
        return value.toInt();
    }

    #! Parses a date literal
    private date parseDateLiteral() {
        hash<DpqlTokenInfo> tok = nextToken();
        # a part of the date or time that is out of its range is reported as such
        if (*string issue = getDateLiteralIssue(tok.value)) {
            addError(issue, "DPQL-E011", tok);
            throw "DPQL-PARSE-ERROR", "Invalid date literal";
        }
        try {
            return date(tok.value);
        } catch (hash<ExceptionInfo> ex) {
            if (isWorkEnded(ex.err)) {
                rethrow;
            }
            addError(sprintf("'%s' can't be read as a date: write it as 2026-10-23, or with a time as "
                "2026-10-23T14:30:00.", tok.value), "DPQL-E011", tok);
            throw "DPQL-PARSE-ERROR", "Invalid date literal";
        }
    }

    #! Returns what is wrong with a part of a date literal that is out of its range, or nothing if no part is
    /** The tokenizer has read the literal as a date (@ref DpqlTokenizer): \c YYYY-MM-DD, optionally followed by a
        time (\c T or a space, \c HH:MM, optional <tt>:SS</tt> and fraction, and an optional time zone)

        @param text the date literal

        @return the message that names the part and its range, or @ref nothing

        @since %DataProvider 3.11
    */
    private static *string getDateLiteralIssue(string text) {
        *list<*string> parts = regex_extract(text, DpqlDateLiteralParts);
        if (!parts) {
            return;
        }
        int year = parts[0].toInt();
        int month = parts[1].toInt();
        int day = parts[2].toInt();
        if (month < 1 || month > 12) {
            return sprintf("'%s' isn't a real date: the month must be from 1 to 12.", text);
        }
        int days = DpqlMonthDays[month - 1];
        if (month == 2 && ((!(year % 4) && (year % 100)) || !(year % 400))) {
            days = 29;
        }
        if (day < 1 || day > days) {
            return sprintf("'%s' isn't a real date: the day must be from 1 to %d in %s %d.", text, days,
                DpqlMonthNames[month - 1], year);
        }
        if (exists parts[3]) {
            if (parts[3].toInt() > 23) {
                return sprintf("'%s' isn't a real time of day: the hour must be from 0 to 23.", text);
            }
            if (parts[4].toInt() > 59) {
                return sprintf("'%s' isn't a real time of day: the minutes must be from 0 to 59.", text);
            }
            if (exists parts[5] && parts[5].toInt() > 59) {
                return sprintf("'%s' isn't a real time of day: the seconds must be from 0 to 59.", text);
            }
        }
    }

    #! Parses a binary literal
    private binary parseBinaryLiteral() {
        hash<DpqlTokenInfo> tok = nextToken();
        string value = tok.value;
        if (value.size() < 3 || value[0] != "<" || value[value.size() - 1] != ">") {
            throw "DPQL-PARSE-ERROR", "Invalid binary literal";
        }
        string hex = substr(value, 1, value.size() - 2);
        return parse_hex_string(hex);
    }

    #! Parses a list or hash literal
    /** The text between the quotes of a quoted value is read like that of any other DPQL string: it takes the
        escapes of @ref unescapeString(), so that a value written by the serializer is read back unchanged and a
        quote can be written in it.  The remaining text is read by
        @ref Util::parse_to_qore_literal_value() "parse_to_qore_literal_value()", which reads a quoted string as it is
        and cannot hold a quote of its own kind: the quoted values are replaced by words before and restored after.
        It reads literal values and inline data only: an expression (\c %EVAL=), a placeholder that reads a file or a
        URL, a placeholder of an unknown type and lists or hashes nested more than 100 levels deep are errors
        (\c DPQL-E013), for all calling code (qore#9695).

        A list or hash holds only literal values: a field reference or a function call is refused, as it would
        otherwise be read as the text of its characters.

        @ref Util::parse_to_qore_value() "parse_to_qore_value()" reads text without quotes up to the next \c ',' or
        \c '=' as one value; what it would read as something other than the text looks like is an error first (see
        @ref DpqlLiteralChecker)
    */
    private auto parseStructuredLiteral() {
        hash<DpqlTokenInfo> tok = nextToken();
        # a ':' between a key and its value is reported before the other errors, as its error says what to write
        # instead (qore#9596)
        DpqlLiteralChecker checker(tok.value);
        hash<auto> issues = checker.getIssues();
        literal_chars_ahead += checker.getCharactersAhead();
        if (issues.colon) {
            throwLiteralIssue(tok, issues.colon);
        }
        auto rv;
        try {
            list<auto> values = ();
            string prefix = DpqlParser::getLiteralWordPrefix(tok.value);
            string text = substituteQuotedValues(tok, prefix, \values);
            checkLiteralItems(tok, text);
            if (issues.other) {
                throwLiteralIssue(tok, issues.other);
            }
            text = DpqlParser::substituteStructuredKeywords(text, prefix, \values);
            rv = restoreQuotedValues(tok, parse_to_qore_literal_value(text), prefix, values);
        } catch (hash<ExceptionInfo> ex) {
            # a PERMISSION-DENIED error and an error that ended the work of the thread are not syntax errors, and an
            # error that was reported is not reported again
            if (ex.err == "PERMISSION-DENIED" || ex.err == "DPQL-PARSE-ERROR"
                || isWorkEnded(ex.err)) {
                rethrow;
            }
            # a form that a literal does not hold (%EVAL=, a placeholder of a file or a URL) or too deep a nesting:
            # the error names the form, from the fixed text of the LITERAL-VALUE-ERROR; any other error of the parser
            # can quote the text of the literal, which can hold a secret, so it is not shown (qore#9695)
            if (ex.err == "LITERAL-VALUE-ERROR") {
                if (ex.arg.reason == "form") {
                    addError(sprintf("A %s holds only literal values and inline data: %s is not accepted. Write the "
                        "text in quotes to use it as a value.", tok.type == DPQL_TOK_HASH ? "hash" : "list",
                        ex.arg.form), "DPQL-E013", tok);
                } else {
                    addError(sprintf("This %s can't be read: %s.", tok.type == DPQL_TOK_HASH ? "hash" : "list",
                        ex.desc), "DPQL-E013", tok);
                }
                throw "DPQL-PARSE-ERROR", "Invalid list/hash literal";
            }
            addError(tok.type == DPQL_TOK_HASH
                    ? "These key-value pairs can't be read: write them between braces, such as {a=1, b=2}."
                    : "This list can't be read: write its values between parentheses, separated by commas, such as "
                        "(1, 2).", "DPQL-E013", tok);
            throw "DPQL-PARSE-ERROR", "Invalid list/hash literal";
        }
        # braces with only commas between them, such as {,}, are not a hash
        if (tok.type == DPQL_TOK_HASH && rv.typeCode() != NT_HASH) {
            addError("These key-value pairs can't be read: write them between braces, such as {a=1, b=2}.",
                "DPQL-E013", tok);
            throw "DPQL-PARSE-ERROR", "Invalid hash literal";
        }
        return rv;
    }

    #! Adds the error for an issue of a list or hash literal and throws
    /** @param tok the list or hash literal token
        @param issue the issue (see @ref DpqlLiteralChecker::getIssues() "DpqlLiteralChecker::getIssues()")

        @throw DPQL-PARSE-ERROR the literal would be read as something else; the error has been added
    */
    private throwLiteralIssue(hash<DpqlTokenInfo> tok, hash<auto> issue) {
        list<string> chars = map $1, tok.value.iterator();
        list<int> start = DpqlParser::getLiteralPosition(tok, chars, issue.start);
        list<int> end = DpqlParser::getLiteralPosition(tok, chars, issue.end);
        addError(issue.message, issue.code, start[0], start[1], end[0], end[1]);
        throw "DPQL-PARSE-ERROR", "Invalid list/hash literal";
    }

    #! Returns the line and column of a character of a literal token
    /** @param tok the literal token
        @param chars the characters of the token
        @param offset the offset of the character in \a chars

        @return the line and the column of the character, as diagnostics give them
    */
    private static list<int> getLiteralPosition(hash<DpqlTokenInfo> tok, list<string> chars, int offset) {
        int line = tok.line;
        int column = tok.column;
        for (int i = 0; i < offset; ++i) {
            if (chars[i] == "\n") {
                ++line;
                column = 1;
            } else {
                ++column;
            }
        }
        return (line, column);
    }

    #! Returns the start of the words that stand for the quoted values of a literal; the text does not have it
    /** Its length hardly depends on the text, as it is written for each quoted value: a number that does not follow the
        usual start anywhere in the text makes it different
    */
    private:internal static string getLiteralWordPrefix(string text) {
        list<string> parts = text.split(LiteralWord);
        if (parts.size() < 2) {
            return LiteralWord;
        }
        hash<string, bool> used = map {$1.toInt().toString(): True}, parts;
        # one of the numbers up to the number of the words in the text is not used
        int n = 0;
        while (used{n}) {
            ++n;
        }
        return sprintf("%s%d_", LiteralWord, n);
    }

    #! Returns the text of a list or hash literal with each quoted value replaced by a word
    /** @param tok the token of the literal
        @param prefix the start of the words, which is not in the text
        @param strings receives the values of the quoted text, unescaped, in the order of the words

        @return the text with the word @a prefix followed by the index of the value and an underscore in place of each
        quoted value
    */
    private string substituteQuotedValues(hash<DpqlTokenInfo> tok, string prefix,
            reference<list<auto>> strings) {
        string text = "";
        string quote = "";
        string content = "";
        bool escaped = False;
        # the last character outside a quoted value that is not white space ("" at the start; a closed quoted value
        # is not a character, it is the flag below)
        string last = "";
        # true when the last thing outside white space is the closing quote of a quoted value
        bool closed = False;
        foreach string c in (tok.value.iterator()) {
            if (quote) {
                if (escaped) {
                    content += c;
                    escaped = False;
                } else if (c == "\\") {
                    content += c;
                    escaped = True;
                } else if (c == quote) {
                    text += sprintf("%s%d_", prefix, strings.size());
                    strings += unescapeString(content);
                    quote = "";
                    content = "";
                    last = "";
                    closed = True;
                } else {
                    content += c;
                }
                continue;
            }
            if (c == "'" || c == '"') {
                # a quoted value starts an item: it follows a "(", "{", "," or "="
                if (closed || (last != "" && last != "(" && last != "{" && last != "," && last != "=")) {
                    throwQuotedFragmentError(tok);
                }
                quote = c;
                continue;
            }
            if (c =~ /^\s$/) {
                text += c;
                continue;
            }
            # a quoted value ends an item: it is followed by a ",", ")", "}" or "="
            if (closed && c != "," && c != ")" && c != "}" && c != "=") {
                throwQuotedFragmentError(tok);
            }
            closed = False;
            last = c;
            text += c;
        }
        if (quote) {
            addError(sprintf("This %s has no closing quote (%s): add one after its last character.",
                tok.type == DPQL_TOK_HASH ? "hash" : "list", quote), "DPQL-E013", tok);
            throw "DPQL-PARSE-ERROR", "Invalid list/hash literal";
        }
        return text;
    }

    #! Throws the error for text that is joined to a quoted value of a list or hash literal
    private throwQuotedFragmentError(hash<DpqlTokenInfo> tok) {
        addError(sprintf("A quoted value of this %s is joined to other text: separate the values with commas, as "
            "in (\"a\", \"b\").", tok.type == DPQL_TOK_HASH ? "hash" : "list"), "DPQL-E013", tok);
        throw "DPQL-PARSE-ERROR", "Invalid list/hash literal";
    }

    #! Throws an error if an item of a list or hash literal is a field reference or a function call
    /** @param tok the token of the literal
        @param text the text of the literal with its quoted values replaced
    */
    private checkLiteralItems(hash<DpqlTokenInfo> tok, string text) {
        # the characters of the text: it is read by character, and a character can be more than one byte
        list<string> chars = map $1, text.iterator();
        int len = chars.size();
        # after an infix operator word, an expression in a list was never read as text, so it is not now
        bool in_word_list = word_list && word_list.tok == tok;
        # an item starts the text of a literal, or follows a "(", a "{", a "," or an "="
        bool item_start = True;
        for (int i = 0; i < len; ++i) {
            string c = chars[i];
            if (c == "," || c == "(" || c == "{" || c == "=") {
                item_start = True;
                continue;
            }
            if (c =~ /^\s$/) {
                continue;
            }
            if (!item_start) {
                continue;
            }
            item_start = False;
            # a word of any characters but the delimiters, followed by a "(": a function call
            int j = i;
            while (j < len && chars[j] !~ /^[\s,(){}="']$/) {
                ++j;
            }
            int k = j;
            while (k < len && chars[k] =~ /^\s$/) {
                ++k;
            }
            bool is_call = j > i && k < len && chars[k] == "(";
            if (in_word_list) {
                checkWordListItem(tok, chars, i);
            }
            if (c == "@" || is_call) {
                addError(sprintf("A %s holds only literal values: %y is a %s. Write the text in quotes to use it as a "
                    "value.", tok.type == DPQL_TOK_HASH ? "hash" : "list", chars[i..(max(j, i + 1) - 1)].join(""),
                    c == "@" ? "field reference" : "function call"), "DPQL-E013", tok);
                throw "DPQL-PARSE-ERROR", "Invalid list/hash literal";
            }
            i = max(j, i + 1) - 1;
        }
    }

    #! Throws an error if an item of the list literal after an infix operator word is an expression
    /** An item is text only if no field reference, template or function call is in it: \c "@" in a word, such as that
        of an e-mail address, is text

        @param tok the token of the list literal
        @param chars the characters of the literal with its quoted values replaced
        @param start the position of the first character of the item

        @throw DPQL-PARSE-ERROR the item is an expression or binary data in the form of an expression; the error has
        been added

        @since %DataProvider 3.37
    */
    private checkWordListItem(hash<DpqlTokenInfo> tok, list<string> chars, int start) {
        int end = start;
        while (end < chars.size() && chars[end] !~ /^[,(){}=]$/) {
            ++end;
        }
        string item = trim(chars[start..(max(end, start + 1) - 1)].join(""));
        if (item =~ /^<(?:[0-9a-fA-F]{2})*>$/) {
            addError(sprintf("Binary data in a list is written as $hexdata%s.", item), "DPQL-E013", tok);
            throw "DPQL-PARSE-ERROR", "Invalid list literal";
        }
        *string kind;
        if (end > start && end < chars.size() && chars[end] == "(") {
            kind = item =~ /^[^\s!+*\/\-]+$/ ? "a function call" : "an expression";
        } else if (item =~ /^@\S*$/) {
            kind = "a field reference";
        } else if (item =~ /^\$[a-zA-Z_][a-zA-Z0-9_\-]*:\S*$/) {
            kind = "a template";
        } else if (item =~ /(?:^|[\s!+*\/\-%&|<>\[])(?:@\S|\$[a-zA-Z_][a-zA-Z0-9_\-]*:)/) {
            kind = "an expression";
        }
        if (kind) {
            string hint = word_list.varargs
                ? sprintf("Write the values as arguments, %s(first, second, ...), or a text in quotes.",
                    word_list.word)
                : "Write the text in quotes to use it as a value.";
            addError(sprintf("A list after '%s' holds only literal values: %y is %s. %s", word_list.word, item, kind,
                hint), "DPQL-E013", tok);
            throw "DPQL-PARSE-ERROR", "Invalid list literal";
        }
    }

    #! Replaces unquoted DPQL keyword literals (\c null, \c true, \c false, case-insensitively) with placeholder words
    /** Uses the exact spellings that @ref DpqlTokenizer::scanIdentifier() and @ref parseValue() accept outside a
        list or hash literal, so @ref Util::parse_to_qore_literal_value() preserves them and
        @ref restoreQuotedValues() restores them as @ref nothing, @ref True or @ref False.  Quoted values have already
        been replaced by placeholder words (and never match these keywords), hash keys (items followed by \c '=') are
        kept as text, and \c %STR= / \c %EVAL= groups are copied verbatim.

        @param text the literal text after @ref substituteQuotedValues()
        @param prefix the placeholder prefix, which does not appear in the literal text
        @param values receives the restored literal values in the order of the placeholder words

        @return the literal text with unquoted keyword values replaced by placeholder words
    */
    private static string substituteStructuredKeywords(string text, string prefix, reference<list<auto>> values) {
        if (text !~ /\b(?:null|true|false)\b/i) {
            return text;
        }
        list<string> chars = map $1, text.iterator();
        int len = chars.size();
        string out = "";
        int i = 0;
        *int verbatim_depth;
        int depth = 0;
        while (i < len) {
            string c = chars[i];
            if (exists verbatim_depth) {
                out += c;
                if (c == "(" || c == "{" || c == "[") {
                    ++depth;
                } else if (c == ")" || c == "}" || c == "]") {
                    --depth;
                    if (depth == verbatim_depth) {
                        remove verbatim_depth;
                    }
                }
                ++i;
                continue;
            }
            if (c == "(" || c == "{" || c == "[") {
                out += c;
                ++i;
                # parse_to_qore_value_intern() recognizes %STR= / %EVAL= only directly at the start of a group
                if (i + 4 < len && chars[i] == "%"
                        && (chars[i..(i + 4)].join("") == "%STR=" || (i + 5 < len
                            && chars[i..(i + 5)].join("") == "%EVAL="))) {
                    verbatim_depth = depth;
                }
                ++depth;
                continue;
            }
            if (c == ")" || c == "}" || c == "]" || c == "," || c == "=") {
                if (c == ")" || c == "}" || c == "]") {
                    --depth;
                }
                out += c;
                ++i;
                continue;
            }
            if (c =~ /^\s$/) {
                out += c;
                ++i;
                continue;
            }
            int start = i;
            if (c == "$") {
                # keep $type<...> placeholders (including base64 '=' padding) intact as one item
                while (i < len && chars[i] !~ /^[(){}\[\],=<]$/) {
                    ++i;
                }
                if (i < len && chars[i] == "<") {
                    ++i;
                    while (i < len && chars[i] != ">") {
                        ++i;
                    }
                    if (i < len) {
                        ++i;
                    }
                }
            }
            while (i < len && chars[i] !~ /^[(){}\[\],=]$/) {
                ++i;
            }
            int end = i;
            while (end > start && chars[end - 1] =~ /^\s$/) {
                --end;
            }
            string raw = chars[start..(end - 1)].join("");
            string trailing = end < i ? chars[end..(i - 1)].join("") : "";
            # a hash key is followed by '=' and always stays text
            if (i >= len || chars[i] != "=") {
                string lwr = raw.lwr();
                if (lwr == "null") {
                    out += sprintf("%s%d_", prefix, values.size());
                    push values, NOTHING;
                    out += trailing;
                    continue;
                }
                if (lwr == "true") {
                    out += sprintf("%s%d_", prefix, values.size());
                    push values, True;
                    out += trailing;
                    continue;
                }
                if (lwr == "false") {
                    out += sprintf("%s%d_", prefix, values.size());
                    push values, False;
                    out += trailing;
                    continue;
                }
            }
            out += raw + trailing;
        }
        return out;
    }

    #! Returns a value read from a list or hash literal with its words replaced by the quoted or keyword values
    /** @param tok the token of the literal
        @param value the value that was read
        @param prefix the start of the words
        @param values the quoted and keyword values in the order of the words

        @throw DPQL-PARSE-ERROR a quoted value is joined to other text; the error has been added
    */
    private auto restoreQuotedValues(hash<DpqlTokenInfo> tok, auto value, string prefix, list<auto> values) {
        if (!values) {
            return value;
        }
        switch (value.typeCode()) {
            case NT_STRING: return restoreQuotedValue(tok, value, prefix, values);
            case NT_LIST: {
                list<auto> rv = ();
                foreach auto item in (value) {
                    push rv, restoreQuotedValues(tok, item, prefix, values);
                }
                return auto_cast(rv);
            }
            case NT_HASH: {
                hash<auto> rv = {};
                foreach hash<auto> i in (value.pairIterator()) {
                    rv{restoreQuotedString(tok, i.key, prefix, values)} = restoreQuotedValues(tok, i.value, prefix,
                        values);
                }
                return rv;
            }
        }
        return value;
    }

    #! Returns the quoted or keyword value that a word stands for, or the text if no such word is in it
    /** The prefix of the words is not in the literal, so a text that has a word and more was read as one value from a
        quoted value and the text around it, such as <tt>%STR="x"=</tt>

        @throw DPQL-PARSE-ERROR a quoted value is joined to other text; the error has been added
    */
    private auto restoreQuotedValue(hash<DpqlTokenInfo> tok, string text, string prefix, list<auto> values) {
        int pos = text.find(prefix);
        if (pos < 0) {
            return text;
        }
        string rest = text.substr(pos + prefix.size());
        # "$" would also match before a line break at the end
        if (pos || rest !~ /^\d+_\z/) {
            throwQuotedFragmentError(tok);
        }
        return values[rest.substr(0, rest.size() - 1).toInt()];
    }

    #! Returns the quoted key string that a word stands for, or the text if no such word is in it
    private string restoreQuotedString(hash<DpqlTokenInfo> tok, string text, string prefix, list<auto> values) {
        return string(restoreQuotedValue(tok, text, prefix, values));
    }

    #! Parses a function call
    /** Resolves the DPQL symbol to the internal expression name using the symbol-to-name
        map. Falls back to direct expression map lookup for backward compatibility with
        old name-based syntax.

        @since DataProvider 3.4 symbol-based resolution
    */
    private hash<DataProviderExpression> parseFunctionCall(hash<DpqlTokenInfo> name_tok) {
        string token_name = name_tok.value;
        if (in_query_mode && DpqlQueryOnlyAggregates{token_name.lwr()}) {
            addError(sprintf("Aggregate '%s()' can only be used as a whole output item with 'as <name>', not inside "
                "a condition or compound expression.", token_name.lwr()), "DPQL-E064", name_tok);
            throw "DPQL-PARSE-ERROR", sprintf("Aggregate '%s()' used outside top-level output item",
                token_name.lwr());
        }

        # Resolve symbol to internal expression name
        # 1. Try symbol→name lookup (new symbol-based syntax)
        # 2. Fall back to direct expression map key lookup (backward compat)
        string name = resolveExpressionName(token_name);

        *string accessor = DpqlWildcardAccessors{name};
        if (exists accessor) {
            addError(accessor
                ? sprintf("'%s' is written as the accessor %s, as in @orders%s.id", token_name, accessor, accessor)
                : sprintf("'%s' is the item of a [*] wildcard and is not written in DPQL", token_name),
                "DPQL-E001", name_tok);
            throw "DPQL-PARSE-ERROR", "Wildcard accessor written as a function call";
        }

        expect(DPQL_TOK_LPAREN, "'('");
        skipWhitespace();

        list<auto> args = ();
        list<hash<DpqlTokenInfo>> arg_tokens = ();
        enterNesting();
        int outer_levels = levels;
        levels = 0;
        if (!atEnd() && peek().type != DPQL_TOK_RPAREN) {
            args = parseArgList(\arg_tokens);
        }
        addLevel();
        levels = max(levels, outer_levels);
        --nesting;

        skipWhitespace();
        expectClosingParen(DpqlParenCall);

        # Validate function name against expression map
        if (expressions && !expressions{name}) {
            addWarning(sprintf("'%s' isn't a function that can be used here: pick one from the list.", token_name),
                "DPQL-W001", name_tok);
        } else if (expressions{name}) {
            hash<DataProviderExpressionInfo> info = expressions{name};
            int expected = info.args.size();
            int actual = args.size();
            if (info.varargs) {
                int min = AbstractDataProvider::getRequiredArgCount(info);
                if (actual < min) {
                    addWarning(
                        sprintf("'%s' needs at least %d value%s in its parentheses; it has %d.",
                            token_name, min, min == 1 ? "" : "s", actual),
                        "DPQL-W002", name_tok);
                }
            } else if (exists info.args && actual != expected) {
                # an expression without an argument signature is not checked; an empty one takes no arguments
                int min_required = AbstractDataProvider::getRequiredArgCount(info);
                if (actual < min_required) {
                    addWarning(
                        sprintf("'%s' needs %s%d value%s in its parentheses; it has %d.",
                            token_name,
                            min_required != expected ? "at least " : "",
                            min_required, min_required == 1 ? "" : "s", actual),
                        "DPQL-W002", name_tok);
                } else if (actual > expected) {
                    addWarning(
                        sprintf("'%s' takes at most %d value%s in its parentheses; it has %d.",
                            token_name, expected, expected == 1 ? "" : "s", actual),
                        "DPQL-W002", name_tok);
                }
            }

            # Type-aware argument validation
            validateFunctionArgTypes(token_name, info, args, arg_tokens);
        }

        hash<DataProviderExpression> rv = <DataProviderExpression>{
            "exp": name,
            "args": args,
        };
        # arguments that must be written as literals, such as the format string of format, which is never taken from
        # data: an error for the built-in expression, also when the expressions that can be used do not include it,
        # as it is the one evaluated then; an expression of the same name defined otherwise has the rules of its
        # definition: its arguments marked literal (DataProvider 3.18)
        if (*hash<DpLiteralArgIssue> issue = dp_definition_literal_arg_issue(name, expressions{name}, args)) {
            addError(issue.msg + ".", "DPQL-E045",
                (issue.pos >= 0 && issue.pos < arg_tokens.size()) ? arg_tokens[issue.pos] : name_tok);
            throw "DPQL-PARSE-ERROR", "An argument that must be written as a literal is not one";
        }
        removeItemWarnings(rv, arg_tokens);
        return rv;
    }

    #! Parses prefix expression operators such as \c map and \c hash_map
    /** Prefix expression operators evaluate one or more argument expressions later
        in an operator-controlled context. They therefore use Qore-like operator
        syntax instead of function-call syntax.
    */
    private hash<DataProviderExpression> parsePrefixExpressionOperator(hash<DpqlTokenInfo> name_tok, string name) {
        hash<auto> spec = DpqlPrefixOperatorSpecs{name};
        int min_args = spec.min;
        int max_args = spec.max;
        list<auto> args = ();
        list<hash<DpqlTokenInfo>> arg_tokens = ();
        enterOperator();
        int outer_levels = levels;
        levels = 0;

        while (args.size() < max_args) {
            skipWhitespace();
            if (atEnd()) {
                addError(args.size() < min_args
                    ? getPrefixOperatorArityMessage(name_tok, name, min_args, max_args)
                    : getMissingValueMessage(),
                    "DPQL-E001", name_tok);
                throw "DPQL-PARSE-ERROR", "Unexpected end of input";
            }

            hash<DpqlTokenInfo> start_tok = peek();
            # push, so that a list literal argument stays one argument
            push args, parseOrExpr();
            arg_tokens += start_tok;
            skipWhitespace();

            if (atEnd() || peek().type != DPQL_TOK_COMMA) {
                break;
            }

            if (args.size() >= max_args) {
                addError(sprintf("'%s' takes at most %d value%s, as in %s: remove this ',' and what follows it.",
                    name_tok.value, max_args, max_args == 1 ? "" : "s", getPrefixOperatorExample(name_tok)),
                    "DPQL-E001", peek());
                throw "DPQL-PARSE-ERROR", "Too many arguments";
            }
            nextToken();
        }

        if (args.size() < min_args) {
            addError(getPrefixOperatorArityMessage(name_tok, name, min_args, max_args), "DPQL-E001", name_tok);
            throw "DPQL-PARSE-ERROR", "Too few arguments";
        }
        addLevel();
        levels = max(levels, outer_levels);
        --operator_nesting;

        if (expressions && expressions{name}) {
            validateFunctionArgTypes(name_tok.value, expressions{name}, args, arg_tokens);
        }

        hash<DataProviderExpression> rv({"exp": name, "args": args});
        removeItemWarnings(rv, arg_tokens);
        return rv;
    }

    #! Returns what a diagnostic says of a prefix expression operator that has fewer values than it needs
    /** @param name_tok the operator's name as written
        @param name the operator's expression name
        @param min_args the number of values that it needs
        @param max_args the number of values that it takes

        @return the message, with an example of the operator

        @since %DataProvider 3.11
    */
    private string getPrefixOperatorArityMessage(hash<DpqlTokenInfo> name_tok, string name, int min_args,
            int max_args) {
        if (min_args == 1) {
            return sprintf("'%s' needs a value after it, as in %s.", name_tok.value,
                getPrefixOperatorExample(name_tok));
        }
        return sprintf("'%s' needs %s%d values, separated by ',', as in %s.", name_tok.value,
            min_args < max_args ? "at least " : "", min_args, getPrefixOperatorExample(name_tok));
    }

    #! Returns an example of a prefix expression operator, written with its name as it is written in the text
    /** @param name_tok the operator's name as written

        @return the example, such as <tt>map \@name, \@users</tt>

        @since %DataProvider 3.11
    */
    private string getPrefixOperatorExample(hash<DpqlTokenInfo> name_tok) {
        string name = resolveExpressionName(name_tok.value);
        *string example = DpqlPrefixOperatorExamples{name};
        if (!example) {
            return name_tok.value + " ...";
        }
        # the example is written with the operator's name as the text writes it
        int space = example.find(" ");
        return name_tok.value + example.substr(space);
    }

    #! Validates argument types against function signature
    /** Checks:
        - \c type_code constraints: ST_Field requires a field reference, ST_Value requires a literal/expression
        - Data type compatibility: inferred argument type vs expected signature type

        @since DataProvider 3.4
    */
    private validateFunctionArgTypes(string name, hash<DataProviderExpressionInfo> info,
            list<auto> args, list<hash<DpqlTokenInfo>> arg_tokens) {
        int check_count = args.size() < info.args.size() ? args.size() : info.args.size();
        for (int i = 0; i < check_count; ++i) {
            hash<DataProviderSignatureTypeInfo> sig = info.args[i];
            auto arg = args[i];
            hash<DpqlTokenInfo> tok = arg_tokens[i];

            bool is_field_ref = arg instanceof hash<DataProviderFieldReference>;

            # Check type_code constraints
            if (sig.type_code == ST_Field && !is_field_ref) {
                addWarning(sprintf("%s must be a field, such as @name.", describeArgument(name, info, i)),
                    "DPQL-W003", tok);
                continue;
            }
            if (sig.type_code == ST_Value && is_field_ref) {
                addWarning(sprintf("%s must be written out, not taken from a field.", describeArgument(name, info, i)),
                    "DPQL-W003", tok);
                continue;
            }

            # Infer argument type and check compatibility
            *AbstractDataProviderType arg_type = inferArgType(arg);
            if (!arg_type) {
                # Cannot determine type (template, complex expression) — skip
                continue;
            }

            # Check if the argument type is compatible with the expected type
            if (!AbstractDataProvider::isArgTypeCompatible(sig.type, arg_type)) {
                addArgTypeWarning(sprintf("%s must be %s, not %s.", describeArgument(name, info, i),
                    getTypeSentenceForm(sig.type), getTypeSentenceForm(arg_type)), sig.type, arg, tok);
            }
        }

        # For varargs, validate remaining args against the last signature type
        if (info.varargs && info.args.size() > 0 && args.size() > info.args.size()) {
            hash<DataProviderSignatureTypeInfo> last_sig = info.args[info.args.size() - 1];
            for (int i = info.args.size(); i < args.size(); ++i) {
                auto arg = args[i];
                hash<DpqlTokenInfo> tok = arg_tokens[i];
                bool is_field_ref = arg instanceof hash<DataProviderFieldReference>;

                if (last_sig.type_code == ST_Field && !is_field_ref) {
                    addWarning(sprintf("Value %d of '%s' must be a field, such as @name.", i + 1, name),
                        "DPQL-W003", tok);
                    continue;
                }
                if (last_sig.type_code == ST_Value && is_field_ref) {
                    addWarning(sprintf("Value %d of '%s' must be written out, not taken from a field.", i + 1, name),
                        "DPQL-W003", tok);
                    continue;
                }

                *AbstractDataProviderType arg_type = inferArgType(arg);
                if (arg_type && !AbstractDataProvider::isArgTypeCompatible(last_sig.type, arg_type)) {
                    addArgTypeWarning(sprintf("Value %d of '%s' must be %s, not %s.", i + 1, name,
                        getTypeSentenceForm(last_sig.type), getTypeSentenceForm(arg_type)), last_sig.type, arg, tok);
                }
            }
        }
    }

    #! Adds a warning for the type of an argument
    /** The warning is remembered if it comes from the type of a field of the record; see @ref removeItemWarnings() */
    private addArgTypeWarning(string message, AbstractDataProviderType type, auto arg, hash<DpqlTokenInfo> tok) {
        addWarning(message, "DPQL-W004", tok);
        *AbstractDataProviderType known = ExpressionTypes::getType(arg, NOTHING, expressions);
        if (!known || AbstractDataProvider::isArgTypeCompatible(type, known)) {
            field_type_warnings += errors.size() - 1;
        }
    }

    #! Removes the warnings that took the fields of the items of a list for fields of the record
    /** An argument is parsed before it is known if it is evaluated for each item of a list, and its fields are then
        those of the item, whose types are not known here.

        @param exp the parsed expression
        @param arg_tokens the first token of each argument
    */
    private removeItemWarnings(hash<DataProviderExpression> exp, list<hash<DpqlTokenInfo>> arg_tokens) {
        if (!field_type_warnings || !(map True, exp.args, DpqlParser::isItemScopedArg(exp, $#))) {
            return;
        }
        # arguments are parsed in the order of the text, so the warnings in these ones are the last ones
        int first = field_type_warnings.size();
        while (first && !DpqlParser::isBefore(errors[field_type_warnings[first - 1]], arg_tokens[0])) {
            --first;
        }
        if (first == field_type_warnings.size()) {
            return;
        }
        # only the end of each list is built again, and only once
        list<int> positions = extract field_type_warnings, first;
        int start = positions[0];
        list<hash<DpqlDiagnostic>> last = extract errors, start;
        int next = 0;
        foreach hash<DpqlDiagnostic> diag in (last) {
            if (positions[next] === start + $#) {
                ++next;
                if (DpqlParser::isInItemScope(diag, exp, arg_tokens)) {
                    continue;
                }
                field_type_warnings += errors.size();
            }
            errors += diag;
        }
    }

    #! Returns @ref True if a diagnostic is in an argument that is evaluated for each item of a list
    private static bool isInItemScope(hash<DpqlDiagnostic> diag, hash<DataProviderExpression> exp,
            list<hash<DpqlTokenInfo>> arg_tokens) {
        # the last argument that starts at the diagnostic or before it
        int pos = 0;
        int end = arg_tokens.size();
        while (end - pos > 1) {
            int middle = (pos + end) / 2;
            if (DpqlParser::isBefore(diag, arg_tokens[middle])) {
                end = middle;
            } else {
                pos = middle;
            }
        }
        return DpqlParser::isItemScopedArg(exp, pos);
    }

    #! Returns @ref True if a diagnostic is before a token in the text
    private static bool isBefore(hash<DpqlDiagnostic> diag, hash<DpqlTokenInfo> tok) {
        return diag.line < tok.line || (diag.line == tok.line && diag.column < tok.column);
    }

    #! Returns how a diagnostic names an argument of a function: by its display name, or by its position
    /** @param name the function's name as written
        @param info the function's definition
        @param i the argument's position, from 0

        @return <tt>The value 'Start' of 'substr'</tt>, or <tt>Value 2 of 'substr'</tt> for an argument without a
        display name

        @since %DataProvider 3.11
    */
    private static string describeArgument(string name, hash<DataProviderExpressionInfo> info, int i) {
        *string display_name = info.arg_info[i].display_name;
        return display_name.val()
            ? sprintf("The value '%s' of '%s'", display_name, name)
            : sprintf("Value %d of '%s'", i + 1, name);
    }

    #! Returns how a sentence names a type: its sentence form in the type catalogue, or its name
    /** @param type the type

        @return the type's @ref DataProvider::DataTypeCatalogueInfo::sentence_form "sentence_form" in the
        @ref DataProvider::DataTypeCatalogue "DataTypeCatalogue" (\c "a whole number"), or its type name for a type
        that the catalogue does not name

        @since %DataProvider 3.11
    */
    private static string getTypeSentenceForm(AbstractDataProviderType type) {
        return DataTypeCatalogue::lookupType(type).sentence_form ?? type.getName();
    }

    #! Reports a comparison whose result is the same for every record
    /** A value compared with itself (the same field, template value or literal, or the same arithmetic on them), or
        a literal compared with a literal, gives the same result whatever the record is, which is almost always a
        mistake in the expression (ex: <tt>\@price > \@price</tt> written for <tt>\@price > \@cost</tt>).

        @param exp a comparison with two arguments
        @param diags the diagnostics to add a \c DPQL-W006 warning to
    */
    private checkConstantComparison(hash<DataProviderExpression> exp, reference<list<hash<DpqlDiagnostic>>> diags) {
        auto left = exp.args[0];
        auto right = exp.args[1];
        *bool result;
        string reason;
        if (DpqlParser::isLiteralArg(left) && DpqlParser::isLiteralArg(right)) {
            # evaluated as a record would evaluate it; a comparison that fails is left to evaluation
            try {
                result = AbstractDataProvider::evalGenericExpressionValue({}, exp, NOTHING).toBool();
            } catch (hash<ExceptionInfo> ex) {
                if (isWorkEnded(ex.err)) {
                    rethrow;
                }
                return;
            }
            reason = "both sides are literal values";
        } else if (left === right && DpqlParser::isStableArg(left)) {
            result = DpqlSelfComparisonResults{exp.exp};
            reason = "it compares a value with itself";
        } else {
            return;
        }
        diags += <DpqlDiagnostic>{
            "severity": "warning",
            "message": sprintf("This comparison is always %s, for every record: %s", result ? "true" : "false",
                reason),
            "code": "DPQL-W006",
            "line": 1,
            "column": 1,
            "end_line": 1,
            "end_column": 1,
        };
    }

    #! Returns True if the argument is a literal value
    private static bool isLiteralArg(auto arg) {
        if (arg instanceof hash<DataProviderExpression>) {
            return arg.exp == DP_EXPR_VALUE && arg.args.size() == 1 && DpqlParser::isLiteralArg(arg.args[0]);
        }
        if (arg instanceof hash<DataProviderFieldReference> || arg instanceof hash<DataProviderTemplateReference>) {
            return False;
        }
        if (arg.typeCode() == NT_LIST) {
            return all DpqlParser::isLiteralArg($1), arg;
        }
        if (arg.typeCode() == NT_HASH) {
            return all DpqlParser::isLiteralArg($1), arg.iterator();
        }
        return True;
    }

    #! Returns True if the argument has one value while an expression is evaluated for a record
    /** A field, a template value and a literal have one value for a record; an expression has one if its operator
        gives the same result for the same arguments.  A function such as \c now() does not.
    */
    private static bool isStableArg(auto arg) {
        if (arg instanceof hash<DataProviderFieldReference> || arg instanceof hash<DataProviderTemplateReference>) {
            return True;
        }
        if (arg instanceof hash<DataProviderExpression>) {
            return DpqlDeterministicOperators{arg.exp} && (all DpqlParser::isStableArg($1), arg.args);
        }
        return DpqlParser::isLiteralArg(arg);
    }

    #! Reports arithmetic operands that the operator cannot combine
    /** Each operand whose kind of value is known (from a literal, a field's type, or nested arithmetic) is checked
        against the operator, from left to right, as the operator combines them; see
        @ref ExpressionTypes::checkArithmetic().

        @param exp an arithmetic expression
        @param diags the diagnostics to add a \c DPQL-E050 error to
    */
    private checkArithmeticOperands(hash<DataProviderExpression> exp, reference<list<hash<DpqlDiagnostic>>> diags) {
        *hash<ExpressionArithmeticMismatch> mismatch = ExpressionTypes::checkArithmetic(exp, fields, expressions);
        if (!mismatch) {
            return;
        }
        diags += <DpqlDiagnostic>{
            "severity": "error",
            "message": sprintf("Operator '%s' cannot be applied to %s and %s: %s", getOpSymbol(mismatch.op),
                mismatch.left_combined
                    ? ExpressionTypes::OperandKindLabels{mismatch.left_kind}
                    : DpqlParser::describeOperand(mismatch.left, mismatch.left_kind),
                DpqlParser::describeOperand(mismatch.right, mismatch.right_kind),
                ExpressionTypes::ArithmeticAccepts{mismatch.op}),
            "code": "DPQL-E050",
            "line": 1,
            "column": 1,
            "end_line": 1,
            "end_column": 1,
        };
    }

    #! Describes an arithmetic operand in a diagnostic
    private static string describeOperand(auto arg, string kind) {
        string label = ExpressionTypes::OperandKindLabels{kind};
        if (arg instanceof hash<DataProviderFieldReference>) {
            return sprintf("'@%s' (%s)", arg.field, label);
        }
        return label;
    }

    #! Infers the type of a parsed argument
    /** @return the type (@ref ExpressionTypes::getType()), or NOTHING if the type is only known when the argument
        is evaluated

        @since DataProvider 3.4
    */
    private *AbstractDataProviderType inferArgType(auto arg) {
        return CheckedExpressionTypes::getType(arg, fields, expressions);
    }

    #! Infers the return type of a parsed expression node
    /** @param exp the parsed expression node
        @return the type (@ref ExpressionTypes::getType()), or NOTHING if the type is only known when the expression
        is evaluated

        @throw DATA-PROVIDER-EXPRESSION-ERROR the expression has too many levels (@ref DpqlMaxExpressionLevels)

        @since DataProvider 3.4
        @since %DataProvider 3.9 the type is given by the expression type rules
        (@ref DataProvider::ExpressionTypes "ExpressionTypes"), so for
        example \c 1 \c + \c 2.5 gives \c float, and \c abs(\@qty) gives the type of the field \c qty
    */
    *AbstractDataProviderType inferExpressionReturnType(hash<DataProviderExpression> exp) {
        return ExpressionTypes::getType(exp, fields, expressions);
    }

    #! Parses an argument list, also collecting the start token of each argument
    /** @param arg_tokens output list populated with the start token of each argument

        @since DataProvider 3.4 added arg_tokens parameter
    */
    private list<auto> parseArgList(reference<list<hash<DpqlTokenInfo>>> arg_tokens) {
        list<auto> args = ();

        # First argument; pushed, so that a list literal argument stays one argument
        hash<DpqlTokenInfo> start_tok = peek();
        push args, parseOrExpr();
        arg_tokens += start_tok;
        skipWhitespace();

        # Additional arguments
        while (!atEnd() && peek().type == DPQL_TOK_COMMA) {
            nextToken();  # consume comma
            skipWhitespace();
            start_tok = peek();
            push args, parseOrExpr();
            arg_tokens += start_tok;
            skipWhitespace();
        }

        return args;
    }

    #! Parses a value list (for 'in' operator)
    private list<auto> parseValueList() {
        list<auto> values = ();

        # First value
        values += parseValue();
        skipWhitespace();

        # Additional values
        while (!atEnd() && peek().type == DPQL_TOK_COMMA) {
            nextToken();  # consume comma
            skipWhitespace();
            values += parseValue();
            skipWhitespace();
        }

        return values;
    }

    #! Parses a DPQL query string into a @ref DataProviderQuery hashdecl
    /** Grammar:
        <tt>[where &lt;cond&gt;] output (* | &lt;item&gt; [, ...]) [group by &lt;field&gt; [, ...]]
        [having &lt;cond&gt;] [order by &lt;name&gt; [asc|desc] [, ...]] [limit &lt;n&gt;] [offset &lt;n&gt;]</tt>

        @param text the DPQL query string to parse
        @return the parsed @ref DataProviderQuery

        @throw DPQL-PARSE-ERROR if the query has syntax or structural errors

        @since %DataProvider 3.80
    */
    hash<DataProviderQuery> parseQuery(string text) {
        hash<DpqlQueryParseResult> result = parseQueryWithInfo(text);
        if (!result.success || !exists result.query) {
            string msg = "DPQL query parse error";
            if (result.diagnostics) {
                msg += sprintf(" at line %d, column %d: %s", result.diagnostics[0].line,
                    result.diagnostics[0].column, result.diagnostics[0].message);
            }
            throw "DPQL-PARSE-ERROR", msg, result.diagnostics;
        }
        return result.query;
    }

    #! Parses a DPQL query string with full diagnostic information and token positions
    /** Checks syntax and structural query rules (codes \c DPQL-E060 through \c DPQL-E072 plus expression level
        limits). Does not run schema field validation against @ref fields; call @ref validateQuery() or
        @ref DataProvider::validateDpqlQuery() to validate field paths and search expressions without duplicate
        diagnostics.

        @param text the DPQL query string to parse
        @return a @ref DpqlQueryParseResult containing the query, positioned diagnostics, and tokens

        @since %DataProvider 3.80
    */
    hash<DpqlQueryParseResult> parseQueryWithInfo(string text) {
        # Reset parser state
        errors = ();
        field_type_warnings = ();
        tokens = ();
        remove prefix_op_paren_tok;
        remove prefix_op_name_tok;
        remove last_tok;
        nesting = 0;
        operator_nesting = 0;
        levels = 0;
        has_first_value = False;
        remove first_value;
        remove word_list;
        read_failed = False;
        remove next_tok;
        whitespace_skipped = False;

        in_query_mode = True;
        hash<auto> qs = {};
        qs.where_fields = ();
        qs.output_items = ();
        qs.output_fields = ();
        qs.group_by = ();
        qs.having_tok = NOTHING;
        qs.having_fields = ();
        qs.order_by = ();
        qs.wildcard_tok = NOTHING;
        qs.limit_tok = NOTHING;
        qs.offset_tok = NOTHING;
        query_spans = qs;
        on_exit {
            in_query_mode = False;
        }

        tokenizer = newTokenizer(text);

        *hash<DataProviderQuery> query;
        bool parse_failed = False;
        try {
            query = parseQueryInternal();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "PERMISSION-DENIED" || isWorkEnded(ex.err)) {
                rethrow;
            }
            parse_failed = True;
            if (ex.err != "DPQL-PARSE-ERROR") {
                addError(sprintf("Internal query parser error: %s", ex.desc), "DPQL-E061",
                    line, column, line, column);
            }
        }

        if (read_failed) {
            tokenizer = new DpqlTokenizer(text, operator_words);
            tokens = ();
        }
        tokens += tokenizer.getAllTokens();

        list<hash<DpqlDiagnostic>> tokenizer_errors = tokenizer.getErrors();
        errors = tokenizer_errors + errors;

        if (!parse_failed && exists query && !((select errors, $1.severity == "error") ? True : False)) {
            list<hash<DpqlDiagnostic>> struct_diags = validateQueryStructure(query, query_spans);
            errors += struct_diags;
        }

        bool has_errors = (select errors, $1.severity == "error") ? True : False;
        if (has_errors) {
            remove query;
        }

        return <DpqlQueryParseResult>{
            "query": query,
            "diagnostics": errors,
            "success": !parse_failed && !has_errors,
            "tokens": tokens,
        };
    }

    #! Validates a parsed @ref DataProviderQuery against optional record fields and server expressions
    /** Checks structural rules, expression level limits, known source field paths (preserving \c exists and item
        scope, and tolerating dynamic/open fields), wildcard \c order \c by field paths, and optional search
        expression rules on \c where_cond. Uses recorded token spans when called on the parser instance that produced
        the query via @ref parseQueryWithInfo().

        @param query the query to validate
        @param fields optional map of available source fields for path and type validation
        @param server_expressions optional map of server-supported search expressions for \c where_cond validation
        @return a list of positioned diagnostics

        @since %DataProvider 3.80
    */
    list<hash<DpqlDiagnostic>> validateQuery(hash<DataProviderQuery> query,
            *hash<string, AbstractDataField> fields,
            *hash<string, hash<DataProviderExpressionInfo>> server_expressions) {
        *hash<auto> spans = query_spans;
        list<hash<DpqlDiagnostic>> diags = validateQueryStructure(query, spans);
        if (diags) {
            return diags;
        }

        if (fields) {
            # Validate where_cond field paths and expression types
            if (query.where_cond) {
                int wf_idx = 0;
                validateQueryExprFields(query.where_cond, fields, spans.where_fields ?? (), \wf_idx, \diags);
                # Include expression-level warnings (e.g., cross-type comparisons) without duplicating field errors
                list<hash<DpqlDiagnostic>> expr_diags = validate(query.where_cond, fields);
                foreach hash<DpqlDiagnostic> d in (expr_diags) {
                    if (d.code != "DPQL-E010") {
                        push diags, d;
                    }
                }
            }

            # Validate group_by field paths
            if (query.group_by) {
                for (int i = 0; i < query.group_by.size(); ++i) {
                    hash<DataProviderFieldReference> gf = query.group_by[i];
                    *hash<DpqlTokenInfo> tok = spans.group_by[i];
                    validateSingleSourceFieldRef(gf, fields, tok, "DPQL-E010", \diags);
                }
            }

            # Validate output expressions
            if (query.output) {
                for (int i = 0; i < query.output.size(); ++i) {
                    hash<DataProviderQueryOutput> o = query.output[i];
                    list<hash<DpqlTokenInfo>> item_ftoks = spans.output_fields[i] ?? ();
                    int of_idx = 0;
                    if (o.expression instanceof hash<DataProviderFieldReference>) {
                        validateSingleSourceFieldRef(cast<hash<DataProviderFieldReference>>(o.expression), fields,
                            item_ftoks[0], "DPQL-E010", \diags);
                    } else if (o.expression instanceof hash<DataProviderExpression>) {
                        hash<DataProviderExpression> oexp = cast<hash<DataProviderExpression>>(o.expression);
                        validateQueryExprFields(oexp, fields, item_ftoks, \of_idx, \diags);
                        list<hash<DpqlDiagnostic>> expr_diags = validate(oexp, fields);
                        foreach hash<DpqlDiagnostic> d in (expr_diags) {
                            if (d.code != "DPQL-E010") {
                                push diags, d;
                            }
                        }
                    }
                }
            } else if (query.order_by) {
                # Wildcard output *: order_by references source fields
                for (int i = 0; i < query.order_by.size(); ++i) {
                    hash<DataProviderQueryOrder> ord = query.order_by[i];
                    *hash<DpqlTokenInfo> tok = spans.order_by[i];
                    validateSingleSourceFieldRef(<DataProviderFieldReference>{"field": ord.name}, fields, tok,
                        "DPQL-E068", \diags);
                }
            }
        }

        if (server_expressions && query.where_cond) {
            diags += validateSearchExpression(query.where_cond, server_expressions);
        }

        return diags;
    }

    #! Creates the tokenizer for a query parse (overridable by test subclasses to inspect read-ahead work)
    private DpqlTokenizer newTokenizer(string text) {
        return new DpqlTokenizer(text, operator_words);
    }

    #! Returns True if the current peeked token starts a query clause
    private bool isQueryClauseStart(hash<DpqlTokenInfo> tok) {
        if (tok.type != DPQL_TOK_IDENTIFIER) {
            return False;
        }
        string lwr = tok.value.lwr();
        switch (lwr) {
            case "where":
            case "output":
            case "having":
            case "limit":
            case "offset":
                return True;
            case "group":
            case "order":
                return tokenizer.peekAheadIsWord("by");
        }
        return False;
    }

    #! Returns True if the current peeked token indicates a missing item in \c order \c by (rather than a contextual keyword name)
    private bool isMissingOrderByItem(hash<DpqlTokenInfo> tok) {
        if (atEnd()) {
            return True;
        }
        if (tok.type == DPQL_TOK_IDENTIFIER) {
            string nlwr = tok.value.lwr();
            if ((nlwr == "limit" || nlwr == "offset") && tokenizer.peekAheadIsSignedInt()) {
                return True;
            }
            if ((nlwr == "group" || nlwr == "order") && tokenizer.peekAheadIsWord("by")) {
                return True;
            }
        }
        return False;
    }

    #! Wraps a parsed expression value into a hash<DataProviderExpression> (for where/having)
    private static hash<DataProviderExpression> wrapQueryCondition(auto parsed) {
        if (parsed instanceof hash<DataProviderExpression>) {
            return parsed;
        }
        if (parsed instanceof hash<DataProviderTemplateReference>) {
            return <DataProviderExpression>{
                "exp": DP_EXPR_TEMPLATE,
                "args": (parsed,),
            };
        }
        return <DataProviderExpression>{
            "exp": DP_EXPR_VALUE,
            "args": (parsed,),
        };
    }

    #! Extracts all DPQL_TOK_FIELD tokens from tokens[start_idx..end_idx-1]
    private list<hash<DpqlTokenInfo>> sliceFieldTokens(int start_idx, int end_idx) {
        list<hash<DpqlTokenInfo>> rv = ();
        for (int i = start_idx; i < end_idx && i < tokens.size(); ++i) {
            if (tokens[i].type == DPQL_TOK_FIELD) {
                push rv, tokens[i];
            }
        }
        return rv;
    }

    #! Checks if a parsed expression slice contains a disallowed 0-arg count() call inside where/having/aggregate
    private checkNoCountZeroInSlice(int start_idx, int end_idx) {
        for (int i = start_idx; i < end_idx && i < tokens.size(); ++i) {
            if (tokens[i].type == DPQL_TOK_IDENTIFIER && tokens[i].value.lwr() == "count") {
                int j = i + 1;
                while (j < end_idx && j < tokens.size()
                        && (tokens[j].type == DPQL_TOK_WHITESPACE || tokens[j].type == DPQL_TOK_NEWLINE)) {
                    ++j;
                }
                if (j < end_idx && j < tokens.size() && tokens[j].type == DPQL_TOK_LPAREN) {
                    int k = j + 1;
                    while (k < end_idx && k < tokens.size()
                            && (tokens[k].type == DPQL_TOK_WHITESPACE || tokens[k].type == DPQL_TOK_NEWLINE)) {
                        ++k;
                    }
                    if (k < end_idx && k < tokens.size() && tokens[k].type == DPQL_TOK_RPAREN) {
                        addError("Aggregate 'count()' can only be used as a whole output item with 'as <name>', "
                            "not inside a condition or compound expression.", "DPQL-E064", tokens[i]);
                        throw "DPQL-PARSE-ERROR", "Aggregate 'count()' used outside top-level output item";
                    }
                }
            }
        }
    }

    #! Parses the full single-provider DPQL query
    private hash<DataProviderQuery> parseQueryInternal() {
        hash<DataProviderQuery> query();
        bool saw_output = False;
        int last_rank = -1;
        hash<string, bool> seen_clauses = {};

        skipWhitespace();
        if (atEnd()) {
            addError("A query requires an 'output' clause, such as 'output *' or 'output @id, @name'.",
                "DPQL-E060", line, column, line, column);
            throw "DPQL-PARSE-ERROR", "Empty query";
        }

        while (!atEnd()) {
            skipWhitespace();
            if (atEnd()) {
                break;
            }
            hash<DpqlTokenInfo> tok = peek();
            if (tok.type == DPQL_TOK_ERROR) {
                nextToken();
                throw "DPQL-PARSE-ERROR", "Tokenizer error";
            }
            if (tok.type != DPQL_TOK_IDENTIFIER) {
                if (!saw_output) {
                    addError(sprintf("Expected 'where' or 'output' clause, got '%s'.", tok.value),
                        "DPQL-E060", tok);
                } else {
                    addError(sprintf("Unexpected token '%s' after query clause.", tok.value),
                        "DPQL-E072", tok);
                }
                throw "DPQL-PARSE-ERROR", sprintf("Unexpected token '%s'", tok.value);
            }

            string kw = tok.value.lwr();
            if (!DpqlQueryClauseRank.hasKey(kw)) {
                if (!saw_output) {
                    addError(sprintf("A query must start with 'where' or 'output', got '%s'.", tok.value),
                        "DPQL-E060", tok);
                } else {
                    addError(sprintf("Unexpected token '%s' after query clause.", tok.value),
                        "DPQL-E072", tok);
                }
                throw "DPQL-PARSE-ERROR", sprintf("Unexpected identifier '%s'", tok.value);
            }

            int rank = DpqlQueryClauseRank{kw};
            if (seen_clauses{kw}) {
                addError(sprintf("Duplicate '%s' clause: each query clause may appear at most once.",
                    kw == "group" ? "group by" : (kw == "order" ? "order by" : kw)), "DPQL-E071", tok);
                throw "DPQL-PARSE-ERROR", sprintf("Duplicate '%s' clause", kw);
            }
            if (rank < last_rank) {
                addError(sprintf("Clause '%s' is out of order; clauses must follow: where, output, group by, "
                    "having, order by, limit, offset.",
                    kw == "group" ? "group by" : (kw == "order" ? "order by" : kw)), "DPQL-E071", tok);
                throw "DPQL-PARSE-ERROR", sprintf("Out-of-order '%s' clause", kw);
            }
            if (rank > 1 && !saw_output) {
                addError(sprintf("Missing required 'output' clause before '%s'.",
                    kw == "group" ? "group by" : (kw == "order" ? "order by" : kw)), "DPQL-E060", tok);
                throw "DPQL-PARSE-ERROR", "Missing required 'output' clause";
            }

            seen_clauses{kw} = True;
            last_rank = rank;

            switch (kw) {
                case "where": {
                    hash<DpqlTokenInfo> where_tok = nextToken();
                    skipWhitespace();
                    if (atEnd() || isQueryClauseStart(peek())) {
                        addError("Expected a condition after 'where', such as 'where @status == \"open\"'.",
                            "DPQL-E061", atEnd() ? where_tok : peek());
                        throw "DPQL-PARSE-ERROR", "Missing condition after 'where'";
                    }
                    int start_idx = tokens.size();
                    # Reject 0-arg count() inside where before parseOrExpr produces a generic paren error
                    if (peek().type == DPQL_TOK_IDENTIFIER && peek().value.lwr() == "count"
                            && tokenizer.peekAheadIsEmptyParens()) {
                        addError("Aggregate 'count()' can only be used as a whole output item with 'as <name>', "
                            "not inside a condition or compound expression.", "DPQL-E064", peek());
                        throw "DPQL-PARSE-ERROR", "Aggregate 'count()' used in where";
                    }
                    auto parsed = parseOrExpr();
                    int end_idx = tokens.size();
                    checkNoCountZeroInSlice(start_idx, end_idx);
                    query.where_cond = wrapQueryCondition(parsed);
                    query_spans.where_fields = sliceFieldTokens(start_idx, end_idx);
                    break;
                }

                case "output": {
                    hash<DpqlTokenInfo> out_tok = nextToken();
                    saw_output = True;
                    skipWhitespace();
                    if (atEnd() || isQueryClauseStart(peek())) {
                        addError("Expected '*' or one or more output items after 'output'.",
                            "DPQL-E061", atEnd() ? out_tok : peek());
                        throw "DPQL-PARSE-ERROR", "Missing items after 'output'";
                    }
                    if (peek().type == DPQL_TOK_OP_MULTIPLY) {
                        query_spans.wildcard_tok = nextToken();
                        skipWhitespace();
                        if (!atEnd() && peek().type == DPQL_TOK_COMMA) {
                            addError("Wildcard 'output *' cannot be combined with explicit output items.",
                                "DPQL-E061", peek());
                            throw "DPQL-PARSE-ERROR", "Cannot mix '*' with explicit output items";
                        }
                    } else {
                        list<hash<DataProviderQueryOutput>> items = ();
                        while (True) {
                            push items, parseQueryOutputItem();
                            skipWhitespace();
                            if (!atEnd() && peek().type == DPQL_TOK_COMMA) {
                                hash<DpqlTokenInfo> comma_tok = nextToken();
                                skipWhitespace();
                                if (atEnd() || isQueryClauseStart(peek())) {
                                    addError("Expected another output item after ','.", "DPQL-E061",
                                        atEnd() ? comma_tok : peek());
                                    throw "DPQL-PARSE-ERROR", "Trailing comma in output";
                                }
                                continue;
                            }
                            break;
                        }
                        query.output = items;
                    }
                    break;
                }

                case "group": {
                    hash<DpqlTokenInfo> grp_tok = nextToken();
                    skipWhitespace();
                    if (atEnd() || peek().type != DPQL_TOK_IDENTIFIER || peek().value.lwr() != "by") {
                        addError("Expected 'by' after 'group', such as 'group by @region'.",
                            "DPQL-E061", atEnd() ? grp_tok : peek());
                        throw "DPQL-PARSE-ERROR", "Expected 'by' after 'group'";
                    }
                    hash<DpqlTokenInfo> by_tok = nextToken();
                    skipWhitespace();
                    if (atEnd() || isQueryClauseStart(peek())) {
                        addError("Expected one or more field references after 'group by', such as 'group by @region'.",
                            "DPQL-E061", atEnd() ? by_tok : peek());
                        throw "DPQL-PARSE-ERROR", "Missing fields after 'group by'";
                    }
                    list<hash<DataProviderFieldReference>> gfields = ();
                    while (True) {
                        hash<DpqlTokenInfo> ftok = peek();
                        if (ftok.type != DPQL_TOK_FIELD) {
                            addError(sprintf("'group by' accepts only field references (such as @region), got '%s'.",
                                ftok.value), "DPQL-E070", ftok);
                            throw "DPQL-PARSE-ERROR", "Non-field in 'group by'";
                        }
                        hash<DpqlTokenInfo> consumed = nextToken();
                        if (consumed.value.size() <= 1) {
                            addError("Invalid field reference in 'group by'.", "DPQL-E070", consumed);
                            throw "DPQL-PARSE-ERROR", "Invalid field reference in 'group by'";
                        }
                        string fname = getFieldTokenName(consumed);
                        skipWhitespace();
                        # Reject expressions or accessors after the field reference in group by
                        if (!atEnd() && peek().type != DPQL_TOK_COMMA && !isQueryClauseStart(peek())) {
                            addError(sprintf("'group by' accepts only field references, not expressions (unexpected '%s').",
                                peek().value), "DPQL-E070", peek());
                            throw "DPQL-PARSE-ERROR", "Expression in 'group by'";
                        }
                        push gfields, <DataProviderFieldReference>{"field": fname};
                        push query_spans.group_by, consumed;

                        if (!atEnd() && peek().type == DPQL_TOK_COMMA) {
                            hash<DpqlTokenInfo> comma_tok = nextToken();
                            skipWhitespace();
                            if (atEnd() || isQueryClauseStart(peek())) {
                                addError("Expected another field reference after ',' in 'group by'.",
                                    "DPQL-E061", atEnd() ? comma_tok : peek());
                                throw "DPQL-PARSE-ERROR", "Trailing comma in 'group by'";
                            }
                            continue;
                        }
                        break;
                    }
                    query.group_by = gfields;
                    break;
                }

                case "having": {
                    hash<DpqlTokenInfo> hav_tok = nextToken();
                    query_spans.having_tok = hav_tok;
                    skipWhitespace();
                    if (atEnd() || isQueryClauseStart(peek())) {
                        addError("Expected a condition after 'having', such as 'having @total > 10'.",
                            "DPQL-E061", atEnd() ? hav_tok : peek());
                        throw "DPQL-PARSE-ERROR", "Missing condition after 'having'";
                    }
                    int start_idx = tokens.size();
                    if (peek().type == DPQL_TOK_IDENTIFIER && peek().value.lwr() == "count"
                            && tokenizer.peekAheadIsEmptyParens()) {
                        addError("Aggregate 'count()' cannot be used inside 'having'; reference the aggregate's "
                            "output alias instead.", "DPQL-E064", peek());
                        throw "DPQL-PARSE-ERROR", "Aggregate 'count()' used in having";
                    }
                    auto parsed = parseOrExpr();
                    int end_idx = tokens.size();
                    checkNoCountZeroInSlice(start_idx, end_idx);
                    query.having = wrapQueryCondition(parsed);
                    query_spans.having_fields = sliceFieldTokens(start_idx, end_idx);
                    break;
                }

                case "order": {
                    hash<DpqlTokenInfo> ord_tok = nextToken();
                    skipWhitespace();
                    if (atEnd() || peek().type != DPQL_TOK_IDENTIFIER || peek().value.lwr() != "by") {
                        addError("Expected 'by' after 'order', such as 'order by total desc'.",
                            "DPQL-E061", atEnd() ? ord_tok : peek());
                        throw "DPQL-PARSE-ERROR", "Expected 'by' after 'order'";
                    }
                    hash<DpqlTokenInfo> by_tok = nextToken();
                    skipWhitespace();
                    if (isMissingOrderByItem(peek())) {
                        addError("Expected one or more field or output names after 'order by'.",
                            "DPQL-E061", atEnd() ? by_tok : peek());
                        throw "DPQL-PARSE-ERROR", "Missing items after 'order by'";
                    }
                    list<hash<DataProviderQueryOrder>> orders = ();
                    while (True) {
                        hash<DpqlTokenInfo> ntok = peek();
                        string oname;
                        if (ntok.type == DPQL_TOK_FIELD) {
                            hash<DpqlTokenInfo> ftok = nextToken();
                            if (ftok.value.size() <= 1) {
                                addError("Invalid field reference in 'order by'.", "DPQL-E068", ftok);
                                throw "DPQL-PARSE-ERROR", "Invalid field reference in 'order by'";
                            }
                            string raw_name = getFieldTokenName(ftok);
                            if (query.output) {
                                # Output alias wins: unescape single-key quoted path (@"a\.b" -> "a.b")
                                list<string> fp = AbstractDataProvider::getFieldPath(raw_name);
                                oname = fp.size() == 1 ? fp[0] : raw_name;
                            } else {
                                oname = raw_name;
                            }
                            push query_spans.order_by, ftok;
                        } else if (ntok.type == DPQL_TOK_IDENTIFIER) {
                            hash<DpqlTokenInfo> itok = nextToken();
                            oname = itok.value;
                            push query_spans.order_by, itok;
                        } else if (ntok.type == DPQL_TOK_STRING) {
                            hash<DpqlTokenInfo> stok = ntok;
                            oname = parseStringLiteral();
                            if (!oname.val()) {
                                addError("An 'order by' name cannot be empty.", "DPQL-E068", stok);
                                throw "DPQL-PARSE-ERROR", "Empty 'order by' name";
                            }
                            push query_spans.order_by, stok;
                        } else {
                            addError(sprintf("Expected an output or field name in 'order by', got '%s'.",
                                ntok.value), "DPQL-E068", ntok);
                            throw "DPQL-PARSE-ERROR", "Invalid 'order by' item";
                        }

                        bool is_desc = False;
                        skipWhitespace();
                        if (!atEnd() && peek().type == DPQL_TOK_IDENTIFIER) {
                            string dir = peek().value.lwr();
                            if (dir == "asc") {
                                nextToken();
                                is_desc = False;
                            } else if (dir == "desc") {
                                nextToken();
                                is_desc = True;
                            }
                        }
                        push orders, <DataProviderQueryOrder>{
                            "name": oname,
                            "desc": is_desc,
                        };

                        skipWhitespace();
                        if (!atEnd() && peek().type == DPQL_TOK_COMMA) {
                            hash<DpqlTokenInfo> comma_tok = nextToken();
                            skipWhitespace();
                            if (isMissingOrderByItem(peek())) {
                                addError("Expected another name after ',' in 'order by'.",
                                    "DPQL-E061", atEnd() ? comma_tok : peek());
                                throw "DPQL-PARSE-ERROR", "Trailing comma in 'order by'";
                            }
                            continue;
                        }
                        break;
                    }
                    query.order_by = orders;
                    break;
                }

                case "limit": {
                    hash<DpqlTokenInfo> ltok = nextToken();
                    query_spans.limit_tok = ltok;
                    query.limit = parseQueryNonNegativeInt("limit", ltok);
                    break;
                }

                case "offset": {
                    hash<DpqlTokenInfo> otok = nextToken();
                    query_spans.offset_tok = otok;
                    query.offset = parseQueryNonNegativeInt("offset", otok);
                    break;
                }
            }
        }

        if (!saw_output) {
            addError("A query requires an 'output' clause, such as 'output *' or 'output @id, @name'.",
                "DPQL-E060", line, column, line, column);
            throw "DPQL-PARSE-ERROR", "Missing required 'output' clause";
        }

        return query;
    }

    #! Parses one item in the \c output clause
    private hash<DataProviderQueryOutput> parseQueryOutputItem() {
        skipWhitespace();
        hash<DpqlTokenInfo> start_tok = peek();
        int field_start_idx = tokens.size();

        *enum<DataProviderAggregate> agg;
        auto expr;
        bool expr_is_null_literal = False;

        if (start_tok.type == DPQL_TOK_IDENTIFIER) {
            string lwr = start_tok.value.lwr();

            # count() -> DataProviderAggregate::Count; count(...) with args -> rejected with guidance
            if (lwr == "count" && tokenizer.peekAheadNonWhitespaceByte() == DpqlByteParenOpen) {
                hash<DpqlTokenInfo> name_tok = nextToken();
                skipWhitespace();
                nextToken();  # consume '('
                skipWhitespace();
                if (!atEnd() && peek().type == DPQL_TOK_RPAREN) {
                    nextToken();  # consume ')'
                    skipWhitespace();
                    # Reject arithmetic/operators around count()
                    if (!atEnd() && peek().type != DPQL_TOK_COMMA && !isQueryClauseStart(peek())
                            && !(peek().type == DPQL_TOK_IDENTIFIER && peek().value.lwr() == "as")) {
                        addError("Aggregate 'count()' must be a whole output item without surrounding operators.",
                            "DPQL-E064", peek());
                        throw "DPQL-PARSE-ERROR", "Expression around aggregate count()";
                    }
                    agg = DataProviderAggregate::Count;
                } else {
                    # Per spec §5: reject count(@items) with guidance to count_values(@items) or (count @items)
                    addError("count() takes no arguments; use count_values(@field) to count non-null values or "
                        "(count @field) to count elements of a list.", "DPQL-E064", name_tok);
                    throw "DPQL-PARSE-ERROR", "count() with arguments in output";
                }
            } else if (DpqlQueryOnlyAggregates{lwr}
                    && tokenizer.peekAheadNonWhitespaceByte() == DpqlByteParenOpen) {
                # count_values(expr) / count_distinct(expr)
                hash<DpqlTokenInfo> name_tok = nextToken();
                skipWhitespace();
                nextToken();  # consume '('
                skipWhitespace();
                if (atEnd() || peek().type == DPQL_TOK_RPAREN) {
                    addError(sprintf("Aggregate '%s()' requires exactly 1 expression argument.", lwr),
                        "DPQL-E064", name_tok);
                    throw "DPQL-PARSE-ERROR", sprintf("Missing argument to aggregate '%s()'", lwr);
                }
                int arg_start_idx = tokens.size();
                if (peek().type == DPQL_TOK_IDENTIFIER && peek().value.lwr() == "count"
                        && tokenizer.peekAheadIsEmptyParens()) {
                    addError("Nested aggregates are not allowed.", "DPQL-E064", peek());
                    throw "DPQL-PARSE-ERROR", "Nested aggregate";
                }
                expr = parseOrExpr();
                if (!exists expr) {
                    expr = NULL;
                    expr_is_null_literal = True;
                }
                int arg_end_idx = tokens.size();
                checkNoCountZeroInSlice(arg_start_idx, arg_end_idx);
                skipWhitespace();
                if (!atEnd() && peek().type == DPQL_TOK_COMMA) {
                    addError(sprintf("Aggregate '%s()' takes exactly 1 expression argument.", lwr),
                        "DPQL-E064", peek());
                    throw "DPQL-PARSE-ERROR", sprintf("Too many arguments to aggregate '%s()'", lwr);
                }
                expectClosingParen(DpqlParenCall);
                skipWhitespace();
                if (!atEnd() && peek().type != DPQL_TOK_COMMA && !isQueryClauseStart(peek())
                        && !(peek().type == DPQL_TOK_IDENTIFIER && peek().value.lwr() == "as")) {
                    addError(sprintf("Aggregate '%s()' must be a whole output item without surrounding operators.",
                        lwr), "DPQL-E064", peek());
                    throw "DPQL-PARSE-ERROR", sprintf("Expression around aggregate '%s()'", lwr);
                }
                agg = DpqlQueryAggregates{lwr};
            } else if (DpqlQueryListReducerAggregates{lwr} && tokenizer.peekAheadIsEmptyParens()) {
                # sum() / avg() / min() / max() with 0 args -> clear DPQL-E064
                addError(sprintf("Aggregate '%s()' requires exactly 1 expression argument.", lwr),
                    "DPQL-E064", start_tok);
                throw "DPQL-PARSE-ERROR", sprintf("Missing argument to aggregate '%s()'", lwr);
            } else {
                expr = parseOrExpr();
                if (!exists expr) {
                    expr = NULL;
                    expr_is_null_literal = True;
                }
                # Whole 1-arg sum/avg/min/max(expr) starting directly with the identifier is a query aggregate
                if (DpqlQueryListReducerAggregates{lwr}
                        && expr instanceof hash<DataProviderExpression>
                        && expr.exp == lwr && expr.args.size() == 1) {
                    agg = DpqlQueryAggregates{lwr};
                    expr = exists expr.args[0] ? expr.args[0] : NULL;
                }
            }
        } else {
            expr = parseOrExpr();
            if (!exists expr) {
                expr = NULL;
                expr_is_null_literal = True;
            }
        }

        int field_end_idx = tokens.size();
        list<hash<DpqlTokenInfo>> item_fields = sliceFieldTokens(field_start_idx, field_end_idx);

        skipWhitespace();
        *string alias;
        *hash<DpqlTokenInfo> alias_tok;
        if (!atEnd() && peek().type == DPQL_TOK_IDENTIFIER && peek().value.lwr() == "as") {
            hash<DpqlTokenInfo> as_tok = nextToken();
            skipWhitespace();
            if (atEnd()) {
                addError("Expected an output name after 'as'.", "DPQL-E062", as_tok);
                throw "DPQL-PARSE-ERROR", "Missing output alias after 'as'";
            }
            hash<DpqlTokenInfo> atok = peek();
            if (atok.type == DPQL_TOK_IDENTIFIER) {
                string alwr = atok.value.lwr();
                if ((alwr == "group" || alwr == "order") && tokenizer.peekAheadIsWord("by")) {
                    addError("Expected an output name after 'as'.", "DPQL-E062", atok);
                    throw "DPQL-PARSE-ERROR", "Missing output alias before clause";
                }
                alias_tok = nextToken();
                alias = alias_tok.value;
            } else if (atok.type == DPQL_TOK_STRING) {
                alias_tok = atok;
                alias = parseStringLiteral();
                if (!alias.val()) {
                    addError("Output alias after 'as' cannot be empty.", "DPQL-E062", alias_tok);
                    throw "DPQL-PARSE-ERROR", "Empty output alias";
                }
            } else {
                addError(sprintf("Expected an identifier or quoted name after 'as', got '%s'.", atok.value),
                    "DPQL-E062", atok);
                throw "DPQL-PARSE-ERROR", "Invalid output alias";
            }
        } else {
            # Without 'as', only a single-key non-aggregate field reference is allowed
            if (!exists agg && !expr_is_null_literal && expr instanceof hash<DataProviderFieldReference>) {
                list<string> fp = AbstractDataProvider::getFieldPath(
                    cast<hash<DataProviderFieldReference>>(expr).field);
                if (fp.size() == 1) {
                    alias = fp[0];
                    alias_tok = start_tok;
                }
            }
            if (!exists alias) {
                addError("An 'as <name>' alias is required for this output item (only single-key field references "
                    "such as @status may omit 'as').", "DPQL-E062", start_tok);
                throw "DPQL-PARSE-ERROR", "Missing required 'as' alias";
            }
        }

        push query_spans.output_items, {
            "start_tok": start_tok,
            "alias_tok": alias_tok ?? start_tok,
        };
        push query_spans.output_fields, item_fields;

        hash<DataProviderQueryOutput> out_item = <DataProviderQueryOutput>{
            "name": alias,
        };
        if (exists agg) {
            out_item.aggregate = agg;
        }
        if (exists expr) {
            out_item.expression = expr;
        }
        return out_item;
    }

    #! Parses a non-negative integer for \c limit or \c offset
    private int parseQueryNonNegativeInt(string clause_name, hash<DpqlTokenInfo> kw_tok) {
        skipWhitespace();
        if (atEnd() || isQueryClauseStart(peek())) {
            addError(sprintf("Expected a non-negative integer after '%s'.", clause_name),
                "DPQL-E069", atEnd() ? kw_tok : peek());
            throw "DPQL-PARSE-ERROR", sprintf("Missing integer after '%s'", clause_name);
        }
        hash<DpqlTokenInfo> tok = peek();
        if (tok.type == DPQL_TOK_OP_MINUS) {
            hash<DpqlTokenInfo> minus_tok = nextToken();
            skipWhitespace();
            hash<DpqlTokenInfo> end_tok = minus_tok;
            if (!atEnd() && peek().type == DPQL_TOK_NUMBER) {
                end_tok = nextToken();
            }
            addError(sprintf("'%s' must be a non-negative integer (>= 0).", clause_name),
                "DPQL-E069", minus_tok.line, minus_tok.column, end_tok.end_line, end_tok.end_column);
            throw "DPQL-PARSE-ERROR", sprintf("Negative '%s'", clause_name);
        }
        if (tok.type != DPQL_TOK_NUMBER) {
            addError(sprintf("'%s' requires a non-negative integer, got '%s'.", clause_name, tok.value),
                "DPQL-E069", tok);
            throw "DPQL-PARSE-ERROR", sprintf("Invalid '%s' value", clause_name);
        }
        hash<DpqlTokenInfo> num_tok = nextToken();
        if (num_tok.value =~ /[.eE]/) {
            addError(sprintf("'%s' must be a non-negative integer (>= 0), got '%s'.", clause_name, num_tok.value),
                "DPQL-E069", num_tok);
            throw "DPQL-PARSE-ERROR", sprintf("Non-integer '%s'", clause_name);
        }
        string norm = regex_subst(num_tok.value, "^0+(?=[0-9])", "");
        int val = num_tok.value.toInt();
        if (val < 0 || string(val) != norm) {
            addError(sprintf("'%s' must be a non-negative 64-bit integer (>= 0), got '%s'.", clause_name,
                num_tok.value), "DPQL-E069", num_tok);
            throw "DPQL-PARSE-ERROR", sprintf("Out-of-range or negative '%s'", clause_name);
        }
        return val;
    }

    #! Creates a positioned diagnostic using an optional token span (falling back to 1:1)
    private static hash<DpqlDiagnostic> makeQueryDiagnostic(string message, string code,
            *hash<DpqlTokenInfo> tok, string severity = "error") {
        return <DpqlDiagnostic>{
            "severity": severity,
            "message": message,
            "code": code,
            "line": tok.line ?? 1,
            "column": tok.column ?? 1,
            "end_line": tok.end_line ?? 1,
            "end_column": tok.end_column ?? 1,
        };
    }

    #! Validates structural query rules with parity to DataProviderQueryPlanner::validateQuery()
    private list<hash<DpqlDiagnostic>> validateQueryStructure(hash<DataProviderQuery> query, *hash<auto> spans) {
        list<hash<DpqlDiagnostic>> diags = ();

        # Expression level and place limits across the whole query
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
            if (*string level_err = DpqlParser::getLevelProblem(all_exprs)) {
                push diags, DpqlParser::getTooManyLevelsDiagnostic(level_err);
                return diags;
            }
        }

        if (exists query.limit && query.limit < 0) {
            push diags, makeQueryDiagnostic(sprintf("'limit' must be >= 0, got %d.", query.limit),
                "DPQL-E069", spans.limit_tok);
        }
        if (exists query.offset && query.offset < 0) {
            push diags, makeQueryDiagnostic(sprintf("'offset' must be >= 0, got %d.", query.offset),
                "DPQL-E069", spans.offset_tok);
        }
        if (exists query.output && !query.output) {
            push diags, makeQueryDiagnostic("'output' cannot be empty; use 'output *' or list output items.",
                "DPQL-E061", NOTHING);
        }
        if (exists query.group_by && !query.group_by) {
            push diags, makeQueryDiagnostic("'group by' list cannot be empty.", "DPQL-E061", NOTHING);
        }
        if (exists query.order_by && !query.order_by) {
            push diags, makeQueryDiagnostic("'order by' list cannot be empty.", "DPQL-E061", NOTHING);
        }

        hash<string, bool> group_fields = {};
        if (query.group_by) {
            for (int i = 0; i < query.group_by.size(); ++i) {
                hash<DataProviderFieldReference> gf = query.group_by[i];
                if (!gf.field.val()) {
                    push diags, makeQueryDiagnostic("'group by' field name cannot be empty.",
                        "DPQL-E070", spans.group_by[i]);
                } else {
                    group_fields{gf.field} = True;
                }
            }
        }

        hash<string, bool> output_names = {};
        hash<string, bool> having_allowed_names = {};
        bool has_agg = False;
        if (query.output) {
            for (int i = 0; i < query.output.size(); ++i) {
                hash<DataProviderQueryOutput> o = query.output[i];
                *hash<DpqlTokenInfo> item_tok = spans.output_items[i].start_tok;
                *hash<DpqlTokenInfo> alias_tok = spans.output_items[i].alias_tok ?? item_tok;
                if (!o.name.val()) {
                    push diags, makeQueryDiagnostic("Output field name cannot be empty.", "DPQL-E062", alias_tok);
                    continue;
                }
                if (output_names{o.name}) {
                    push diags, makeQueryDiagnostic(sprintf("Duplicate output field name '%s'.", o.name),
                        "DPQL-E063", alias_tok);
                    continue;
                }
                output_names{o.name} = True;

                if (exists o.aggregate) {
                    has_agg = True;
                    having_allowed_names{o.name} = True;
                    if (o.aggregate == DataProviderAggregate::Count) {
                        if (exists o.expression) {
                            push diags, makeQueryDiagnostic(
                                sprintf("Output '%s': count() aggregate must not specify an expression.", o.name),
                                "DPQL-E064", item_tok);
                        }
                    } else if (!exists o.expression) {
                        push diags, makeQueryDiagnostic(
                            sprintf("Output '%s': aggregate '%s' requires an expression.", o.name, o.aggregate),
                            "DPQL-E064", item_tok);
                    }
                } else if (o.expression instanceof hash<DataProviderFieldReference>) {
                    string fname = cast<hash<DataProviderFieldReference>>(o.expression).field;
                    if (group_fields{fname}) {
                        having_allowed_names{o.name} = True;
                    }
                }
            }
        }

        bool is_grouped = boolean(query.group_by) || has_agg;
        if (is_grouped) {
            if (!query.output) {
                push diags, makeQueryDiagnostic(
                    "Wildcard 'output *' cannot be used with 'group by'; list group fields and aggregates explicitly.",
                    "DPQL-E065", spans.wildcard_tok);
            } else {
                for (int i = 0; i < query.output.size(); ++i) {
                    hash<DataProviderQueryOutput> o = query.output[i];
                    if (exists o.aggregate) {
                        continue;
                    }
                    if (!(o.expression instanceof hash<DataProviderFieldReference>)
                            || !group_fields{cast<hash<DataProviderFieldReference>>(o.expression).field}) {
                        push diags, makeQueryDiagnostic(
                            sprintf("Output '%s' is neither an aggregate nor a 'group by' field.", o.name),
                            "DPQL-E065", spans.output_items[i].start_tok);
                    }
                }
            }
        }

        if (query.having) {
            if (!is_grouped) {
                push diags, makeQueryDiagnostic(
                    "'having' requires 'group by' or at least one aggregate in 'output'.",
                    "DPQL-E066", spans.having_tok);
            } else {
                int hf_idx = 0;
                validateHavingFieldRefs(query.having, having_allowed_names, spans.having_fields ?? (),
                    \hf_idx, \diags);
            }
        }

        if (query.order_by) {
            for (int i = 0; i < query.order_by.size(); ++i) {
                hash<DataProviderQueryOrder> ord = query.order_by[i];
                *hash<DpqlTokenInfo> otok = spans.order_by[i];
                if (!ord.name.val()) {
                    push diags, makeQueryDiagnostic("'order by' field name cannot be empty.", "DPQL-E068", otok);
                } else if (query.output && !output_names{ord.name}) {
                    push diags, makeQueryDiagnostic(
                        sprintf("'order by' references '%s', which is not an output field name.", ord.name),
                        "DPQL-E068", otok);
                }
            }
        }

        return diags;
    }

    #! Validates field references in \c having against allowed group-key and aggregate output names
    private validateHavingFieldRefs(hash<DataProviderExpression> exp, hash<string, bool> allowed_names,
            list<hash<DpqlTokenInfo>> ftoks, reference<int> idx, reference<list<hash<DpqlDiagnostic>>> diags) {
        foreach auto arg in (exp.args) {
            if (DpqlParser::isItemScopedArg(exp, $#)) {
                idx += countExprFieldRefs(arg);
                continue;
            }
            if (arg instanceof hash<DataProviderFieldReference>) {
                *hash<DpqlTokenInfo> tok = ftoks[idx++];
                string fname = cast<hash<DataProviderFieldReference>>(arg).field;
                if (!DataProviderQueryPlanner::isHavingName(fname, allowed_names)) {
                    push diags, makeQueryDiagnostic(
                        sprintf("'having' references '%s', which is not a grouped key or aggregate output name.",
                            fname),
                        "DPQL-E067", tok);
                }
            } else if (arg instanceof hash<DataProviderExpression>) {
                validateHavingFieldRefs(cast<hash<DataProviderExpression>>(arg), allowed_names, ftoks, \idx, \diags);
            }
        }
    }

    #! Counts DataProviderFieldReference nodes inside an expression argument to keep token index aligned
    private static int countExprFieldRefs(auto node) {
        if (node instanceof hash<DataProviderFieldReference>) {
            return 1;
        }
        if (node instanceof hash<DataProviderExpression>) {
            int n = 0;
            foreach auto arg in (node.args) {
                n += countExprFieldRefs(arg);
            }
            return n;
        }
        return 0;
    }

    #! Validates source field paths inside a query expression with exact token positions
    private validateQueryExprFields(hash<DataProviderExpression> exp, hash<string, AbstractDataField> fields,
            list<hash<DpqlTokenInfo>> ftoks, reference<int> idx, reference<list<hash<DpqlDiagnostic>>> diags) {
        if (exp.exp == DP_OP_EXISTS) {
            idx += countExprFieldRefs(exp);
            return;
        }
        foreach auto arg in (exp.args) {
            if (DpqlParser::isItemScopedArg(exp, $#)) {
                idx += countExprFieldRefs(arg);
                continue;
            }
            if (arg instanceof hash<DataProviderFieldReference>) {
                *hash<DpqlTokenInfo> tok = ftoks[idx++];
                validateSingleSourceFieldRef(cast<hash<DataProviderFieldReference>>(arg), fields, tok, "DPQL-E010",
                    \diags);
            } else if (arg instanceof hash<DataProviderExpression>) {
                validateQueryExprFields(cast<hash<DataProviderExpression>>(arg), fields, ftoks, \idx, \diags);
            }
        }
    }

    #! Validates a single source field reference against closed record schema fields
    private validateSingleSourceFieldRef(hash<DataProviderFieldReference> ref, hash<string, AbstractDataField> fields,
            *hash<DpqlTokenInfo> tok, string code, reference<list<hash<DpqlDiagnostic>>> diags) {
        list<string> path = ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field);
        *string err;
        if (!fields.hasKey(path[0])) {
            err = path.size() == 1
                ? sprintf("Unknown field '%s'", ref.field)
                : sprintf("Unknown field '%s' in '%s' (at top level)", path[0], ref.field);
        } else {
            err = AbstractDataProvider::getFieldReferencePathProblem(ref, fields);
        }
        if (err) {
            push diags, makeQueryDiagnostic(err, code, tok);
        }
    }
}

# Checks a list or hash literal for text that would be read as something other than it looks
/* A list or hash literal is read by @ref Util::parse_to_qore_value() "parse_to_qore_value()", which reads text
    without quotes up to the next <tt>','</tt> or <tt>'='</tt> as one value; so these would silently give other
    values than the text looks like, and are errors (qore#9596):
    - a <tt>':'</tt> between a key and its value (\c DPQL-E014): <tt>{id: 1}</tt> would be the text
      <tt>"id: 1"</tt>, and <tt>(id: 1, name: "Ada")</tt> a list of texts; a key without quotes that has a
      <tt>':'</tt>, as in <tt>{a:b=1}</tt>, is also \c DPQL-E014
    - an entry between braces without <tt>'='</tt> (\c DPQL-E013): <tt>{a, b=1}</tt> would be a list
    - a bracket that is not closed (\c DPQL-E013): <tt>(a, {b=1)</tt> would be the text <tt>"a, {b=1)"</tt>; the
      brackets after <tt>\%STR=</tt> count too, and nothing else of the literal is checked
    - two values without a <tt>','</tt> between them (\c DPQL-E001): <tt>(1 2, 3)</tt> would have the text
      <tt>"1 2"</tt>, and <tt>(a "b")</tt> two values; a date with a time after a space is one value

    The lists and hashes in the literal are checked too, but not the text after <tt>\%STR=</tt>, which is taken as
    it is, or after <tt>\%EVAL=</tt>, which is refused when the literal is read.  A <tt>':'</tt> between a key and
    its value is reported before any other issue of the literal, as its error says what to write instead.

    The state is in members and not in references, as each access to a reference that is passed on for brackets inside
    each other costs more with each level.
*/
class DpqlLiteralChecker {
    private:internal {
        #! The characters of the literal: positions in diagnostics count characters
        list<string> chars;
        #! The first \c DPQL-E014 issue as \c colon and the first other one as \c other
        hash<auto> found = {};
        #! The offsets of the closing brackets that were found by those of the opening ones
        hash<string, int> group_ends = {};
        #! The number of characters read to find closing brackets
        int chars_ahead = 0;
        #! The offset of the last bracket that was open where the search for a closing bracket ended without it
        int unclosed = 0;
    }

    #! Creates the object with the text of the literal
    constructor(string text) {
        chars = map $1, text.iterator();
    }

    #! Returns the first issues of the literal
    /** @return the first \c DPQL-E014 issue of the literal as \c colon and the first other one as \c other, each with
        \c code, \c message, and \c start and \c end in characters; there is no key for an issue that the literal does
        not have
    */
    hash<auto> getIssues() {
        checkLiteralGroup(0, chars.size(), False, "(", ")");
        return found;
    }

    #! Returns the number of characters read to find closing brackets
    int getCharactersAhead() {
        return chars_ahead;
    }

    #! Records an issue of a literal: the first \c DPQL-E014 issue as \c colon, the first other one as \c other
    /** @return True for a \c DPQL-E014 issue, which ends the check of the literal
    */
    private:internal bool addLiteralIssue(string code, string message, int start, int end) {
        string key = code == "DPQL-E014" ? "colon" : "other";
        if (!found{key}) {
            found{key} = {"code": code, "message": message, "start": start, "end": end};
        }
        return key == "colon";
    }

    #! Checks the entries of a list or a hash of a literal
    /** The entries are read as @ref Util::parse_to_qore_value() "parse_to_qore_value()" reads them: separated by
        <tt>','</tt>, each made of text without quotes, quoted text, brackets and their content, \c $type<...>
        placeholders and <tt>'='</tt>; a quote in quoted text is escaped with a backslash, as in DPQL strings

        @param start the offset of the first character of the entries
        @param end the offset after the last character of the entries
        @param is_hash True if the entries are between braces
        @param open the opening bracket of the entries, as a diagnostic names it
        @param close the closing bracket of the entries, as a diagnostic names it
        @param level the number of brackets around the entries

        @return True if a \c DPQL-E014 issue was found, which ends the check of the literal
    */
    private:internal bool checkLiteralGroup(int start, int end, bool is_hash, string open, string close,
            int level = 0) {
        # brackets with more levels are refused when the literal is read
        if (level > DpqlMaxExpressionLevels) {
            return False;
        }
        # the text after %STR= or %EVAL= is taken as it is
        string prefix = "";
        for (int i = start; i < end && i < (start + 6); ++i) {
            prefix += chars[i];
        }
        if (prefix =~ /^%(STR|EVAL)=/) {
            return False;
        }
        # the items of the current entry
        list<hash<auto>> items = ();
        int i = start;
        while (True) {
            if (i >= end || chars[i] == ",") {
                if (checkLiteralEntry(items, is_hash, open, close, level)) {
                    return True;
                }
                if (i >= end) {
                    break;
                }
                items = ();
                ++i;
                continue;
            }
            # most entries of a list are text without quotes, spaces or placeholders, which has no issue
            if (!is_hash && !items) {
                int j = i;
                while (j < end && !DpqlLiteralDelimiters{chars[j]} && chars[j] != "$" && !isLiteralSpace(chars[j])) {
                    ++j;
                }
                if (j > i && (j >= end || chars[j] == ",")) {
                    i = j;
                    continue;
                }
            }
            string c = chars[i];
            if (c == "=") {
                items += {"type": "=", "start": i, "end": i + 1};
                ++i;
                continue;
            }
            if (c == "\"" || c == "'") {
                int j = findLiteralQuoteEnd(i, end);
                if (j < 0) {
                    # text that is not closed is refused when the literal is read
                    break;
                }
                items += {"type": "quoted", "start": i, "end": j + 1};
                i = j + 1;
                continue;
            }
            if (*string closer = DpqlLiteralClosers{c}) {
                int j = findLiteralGroupEnd(i, end);
                if (j < 0) {
                    # the literal would be read as one text; a quote that is not closed is reported before this
                    addLiteralIssue("DPQL-E013", sprintf(DpqlLiteralBracketMessage, chars[unclosed],
                        DpqlLiteralClosers{chars[unclosed]}), unclosed, unclosed + 1);
                    break;
                }
                items += {"type": "group", "start": i, "end": j + 1, "is_hash": c == "{", "open": c,
                    "close": closer};
                i = j + 1;
                continue;
            }
            if (isLiteralPlaceholder(i, end)) {
                int j = i;
                while (j < end && chars[j] != ">") {
                    ++j;
                }
                if (j >= end) {
                    # a placeholder that is not closed is refused when the literal is read
                    break;
                }
                items += {"type": "placeholder", "start": i, "end": j + 1};
                i = j + 1;
                continue;
            }
            # text without quotes: up to the next separator, quote, bracket or placeholder, without the spaces around
            int j = i;
            while (j < end && !DpqlLiteralDelimiters{chars[j]} && !isLiteralPlaceholder(j, end)) {
                ++j;
            }
            int s = i;
            while (s < j && isLiteralSpace(chars[s])) {
                ++s;
            }
            int e = j;
            while (e > s && isLiteralSpace(chars[e - 1])) {
                --e;
            }
            if (s < e) {
                items += {"type": "raw", "start": s, "end": e};
            }
            i = j;
        }
        return False;
    }

    #! Checks an entry of a list or a hash of a literal
    /** @param items the items of the entry
        @param is_hash True if the entry is between braces
        @param open the opening bracket of the entry, as a diagnostic names it
        @param close the closing bracket of the entry, as a diagnostic names it
        @param level the number of brackets around the entry

        @return True if a \c DPQL-E014 issue was found, which ends the check of the literal
    */
    private:internal bool checkLiteralEntry(list<hash<auto>> items, bool is_hash, string open, string close,
            int level) {
        if (!items) {
            return False;
        }
        # the items before and after the '='
        list<hash<auto>> key = ();
        list<hash<auto>> value = ();
        int eq_count = 0;
        foreach hash<auto> item in (items) {
            if (item.type == "=") {
                ++eq_count;
            } else if (eq_count) {
                push value, item;
            } else {
                push key, item;
            }
        }
        if (eq_count > 1 || (eq_count && !key)) {
            # more than one '=' and a '=' without a key are refused when the literal is read
            return False;
        }
        if (eq_count) {
            if (key.size() > 1) {
                if (checkLiteralFollows(key, open, close)) {
                    return True;
                }
            } else if (key[0].type == "raw") {
                for (int i = key[0].start; i < key[0].end; ++i) {
                    if (chars[i] == ":") {
                        return addLiteralIssue("DPQL-E014", DpqlColonKeyMessage, i, i + 1);
                    }
                }
            }
            if (value.size() > 1) {
                if (checkLiteralFollows(value, open, close)) {
                    return True;
                }
            }
            # a key without quotes with a space in it is more than one value, as a value is
            foreach hash<auto> item in (key + value) {
                if (checkLiteralItem(item, open, close, level)) {
                    return True;
                }
            }
            return False;
        }
        if (is_hash) {
            # a ':' in the text without quotes of an entry without '=' is a ':' instead of '='
            foreach hash<auto> item in (items) {
                if (item.type != "raw") {
                    continue;
                }
                for (int i = item.start; i < item.end; ++i) {
                    if (chars[i] == ":") {
                        return addLiteralIssue("DPQL-E014", DpqlColonSeparatorMessage, i, i + 1);
                    }
                }
            }
            addLiteralIssue("DPQL-E013", DpqlHashEntryNeedsEqMessage, items[0].start, items.last().end);
        } else if (items.size() > 1) {
            if (checkLiteralFollows(items, open, close)) {
                return True;
            }
        }
        foreach hash<auto> item in (items) {
            if (checkLiteralItem(item, open, close, level)) {
                return True;
            }
        }
        return False;
    }

    #! Checks the values of an entry of a literal with more than one value before or after its '='
    /** A ':' at the start or at the end of text without quotes is between it and another value, such as in
        <tt>name: "Ada"</tt> (\c DPQL-E014); otherwise the second value follows the first one without a
        <tt>','</tt> (\c DPQL-E001)

        @param items the values: more than one
        @param open the opening bracket of the entry, as a diagnostic names it
        @param close the closing bracket of the entry, as a diagnostic names it

        @return True if a \c DPQL-E014 issue was found, which ends the check of the literal
    */
    private:internal bool checkLiteralFollows(list<hash<auto>> items, string open, string close) {
        foreach hash<auto> item in (items) {
            if (item.type != "raw") {
                continue;
            }
            if (chars[item.start] == ":") {
                return addLiteralIssue("DPQL-E014", DpqlColonSeparatorMessage, item.start, item.start + 1);
            }
            if (chars[item.end - 1] == ":") {
                return addLiteralIssue("DPQL-E014", DpqlColonSeparatorMessage, item.end - 1, item.end);
            }
        }
        return addLiteralIssue("DPQL-E001", getLiteralFollowsMessage(open, close), items[1].start,
            items[1].end);
    }

    #! Checks a value of a literal: the entries of brackets, and text without quotes with a space in it
    /** @param item the value
        @param open the opening bracket of the entry of the value, as a diagnostic names it
        @param close the closing bracket of the entry of the value, as a diagnostic names it
        @param level the number of brackets around the value

        @return True if a \c DPQL-E014 issue was found, which ends the check of the literal
    */
    private:internal bool checkLiteralItem(hash<auto> item, string open, string close, int level) {
        if (item.type == "group") {
            return checkLiteralGroup(item.start + 1, item.end - 1, item.is_hash, item.open, item.close,
                level + 1);
        }
        if (item.type != "raw") {
            return False;
        }
        # text without quotes with a space in it is more than one value, but for a date with a time after a space
        int i = item.start;
        while (i < item.end && !isLiteralSpace(chars[i])) {
            ++i;
        }
        if (i == item.end) {
            return False;
        }
        string text = "";
        for (int j = item.start; j < item.end; ++j) {
            text += chars[j];
        }
        if (regex(text, DpqlSpacedDateTime)) {
            return False;
        }
        # a ':' before the space is between a key and its value, such as in "id: 1"
        if (chars[i - 1] == ":") {
            return addLiteralIssue("DPQL-E014", DpqlColonSeparatorMessage, i - 1, i);
        }
        while (isLiteralSpace(chars[i])) {
            ++i;
        }
        return addLiteralIssue("DPQL-E001", getLiteralFollowsMessage(open, close), i, item.end);
    }

    #! Returns what a diagnostic says of a value that follows another in a literal without a ',' between them
    private:internal string getLiteralFollowsMessage(string open, string close) {
        return sprintf("Something follows a complete value here: separate the values with ',', or close the '%s' "
            "with '%s'.", open, close);
    }

    #! Returns the offset of the quote that closes the quoted text that starts at \a start, or -1 if none does
    /** A backslash escapes the character after it, as in DPQL strings
    */
    private:internal int findLiteralQuoteEnd(int start, int end) {
        string quote = chars[start];
        for (int i = start + 1; i < end; ++i) {
            if (chars[i] == "\\") {
                ++i;
            } else if (chars[i] == quote) {
                return i;
            }
        }
        return -1;
    }

    #! Returns the offset of the bracket that closes the bracket at \a start of a literal, or -1 if none does
    /** A closing bracket closes only the last open one, as @ref Util::parse_to_qore_value() "parse_to_qore_value()"
        reads them, and brackets in quoted text are text

        The ends of the brackets inside are found with it and kept, so that the text of brackets inside each other is
        read once and not again for each of them.

        If there is none, \c unclosed is the last bracket that is open at the end: the one that misses its bracket.

        @param start the offset of the opening bracket
        @param end the offset after the last character to read
    */
    private:internal int findLiteralGroupEnd(int start, int end) {
        if (*int known = group_ends{start}) {
            # the text around the literal's part can read a quote in it another way
            if (known < end) {
                return known;
            }
            unclosed = start;
            return -1;
        }
        hash<string, int> ends = {};
        list<string> closers = ();
        list<int> starts = ();
        int rv = -1;
        for (int i = start; i < end; ++i) {
            string c = chars[i];
            if (c == "\"" || c == "'") {
                i = findLiteralQuoteEnd(i, end);
                if (i < 0) {
                    break;
                }
                continue;
            }
            if (*string closer = DpqlLiteralClosers{c}) {
                push closers, closer;
                push starts, i;
                continue;
            }
            if (closers && c == closers.last()) {
                pop closers;
                ends{pop starts} = i;
                if (!closers) {
                    rv = i;
                    break;
                }
            }
        }
        if (rv < 0) {
            unclosed = starts.last();
        }
        chars_ahead += (rv < 0 ? end : rv + 1) - start;
        group_ends += ends;
        return rv;
    }

    #! Returns True if a \c $type<...> placeholder of a literal starts at \a i
    /** As @ref Util::parse_to_qore_value() "parse_to_qore_value()" reads them: a \c $, letters and digits, and
        <tt>'<'</tt>
    */
    private:internal bool isLiteralPlaceholder(int i, int end) {
        if (chars[i] != "$") {
            return False;
        }
        int j = i + 1;
        while (j < end && chars[j] =~ /^[a-zA-Z0-9]$/) {
            ++j;
        }
        return j < end && chars[j] == "<";
    }

    #! Returns True if the character is a space in a literal
    private:internal bool isLiteralSpace(string c) {
        return c == " " || c == "\t" || c == "\r" || c == "\n";
    }
}

} # namespace DataProvider
