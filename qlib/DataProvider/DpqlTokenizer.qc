# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file DpqlTokenizer.qc DPQL tokenizer implementation

/*  DpqlTokenizer.qc Copyright 2026 Qore Technologies, s.r.o.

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

/** @defgroup dpql_token_types DPQL Token Type Constants
    These constants define the different token types recognized by @ref DpqlTokenizer
*/
#!@{

#! Field reference (\c \@field or <tt>\@\"quoted field\"</tt>)
public const DPQL_TOK_FIELD = 1;
#! String literal ("string" or 'string')
public const DPQL_TOK_STRING = 2;
#! Numeric literal (123, 45.67, -123)
public const DPQL_TOK_NUMBER = 3;
#! Boolean literal (true, false)
public const DPQL_TOK_BOOLEAN = 4;
#! Null literal
public const DPQL_TOK_NULL = 5;
#! Identifier (function names, keywords like between, and, in)
public const DPQL_TOK_IDENTIFIER = 6;
#! Date literal (ISO-8601)
public const DPQL_TOK_DATE = 7;
#! Binary literal (<tt>&lt;hex&gt;</tt>)
public const DPQL_TOK_BINARY = 8;
#! List literal (parse_to_qore_value format)
public const DPQL_TOK_LIST = 21;
#! Hash literal (parse_to_qore_value format)
public const DPQL_TOK_HASH = 22;
#! Equals operator (==)
public const DPQL_TOK_OP_EQ = 10;
#! Not equals operator (!=)
public const DPQL_TOK_OP_NE = 11;
#! Strictly equals operator (===): equal in type and value
/** @since DataProvider 3.20
*/
public const DPQL_TOK_OP_STRICT_EQ = 43;
#! Strictly not equals operator (!==)
/** @since DataProvider 3.20
*/
public const DPQL_TOK_OP_STRICT_NE = 44;
#! Less than operator (<)
public const DPQL_TOK_OP_LT = 12;
#! Less than or equals operator (<=)
public const DPQL_TOK_OP_LE = 13;
#! Greater than operator (>)
public const DPQL_TOK_OP_GT = 14;
#! Greater than or equals operator (>=)
public const DPQL_TOK_OP_GE = 15;
#! Logical AND operator (&&)
public const DPQL_TOK_OP_AND = 16;
#! Logical OR operator (||)
public const DPQL_TOK_OP_OR = 17;
#! Logical NOT operator (!)
public const DPQL_TOK_OP_NOT = 18;
#! Regex match operator (=~)
public const DPQL_TOK_OP_REGEX = 19;
#! Regex pattern (/pattern/flags)
public const DPQL_TOK_REGEX = 20;
#! Regex non-match operator (!~)
public const DPQL_TOK_OP_NMATCH = 28;
#! Addition operator (+)
public const DPQL_TOK_OP_PLUS = 23;
#! Subtraction operator (-)
public const DPQL_TOK_OP_MINUS = 24;
#! Multiplication operator (*)
public const DPQL_TOK_OP_MULTIPLY = 25;
#! Division operator (/)
public const DPQL_TOK_OP_DIVIDE = 26;
#! Modulus operator (%)
public const DPQL_TOK_OP_MOD = 27;
#! Left parenthesis
public const DPQL_TOK_LPAREN = 30;
#! Right parenthesis
public const DPQL_TOK_RPAREN = 31;
#! Comma
public const DPQL_TOK_COMMA = 32;
#! Left bracket (for index/slice accessor)
public const DPQL_TOK_LBRACKET = 33;
#! Right bracket (for index/slice accessor)
public const DPQL_TOK_RBRACKET = 34;
#! Left brace (for key accessor, NOT hash literal)
public const DPQL_TOK_LBRACE = 35;
#! Right brace (for key accessor)
public const DPQL_TOK_RBRACE = 36;
#! Range operator (..)
public const DPQL_TOK_RANGE = 37;
#! Dot (for member access after accessor)
public const DPQL_TOK_DOT = 38;
#! Template reference ($context:value)
public const DPQL_TOK_TEMPLATE = 39;
#! Whitespace (spaces, tabs)
public const DPQL_TOK_WHITESPACE = 40;
#! Newline character
public const DPQL_TOK_NEWLINE = 41;
#! Wildcard in an accessor: the \c * of <tt>[*]</tt> and \c {*}
/** @since DataProvider 3.10
*/
public const DPQL_TOK_WILDCARD = 42;
#! End of input
public const DPQL_TOK_EOF = 50;
#! Error token (invalid input)
public const DPQL_TOK_ERROR = 99;

#!@}

#! The identifiers that the tokenizer reads as keywords in any case, by lowercase name
/** A key with one of these names is quoted when it is written, as a bare key it would be read as the keyword

    @since DataProvider 3.10.1
*/
const DpqlKeywordIdentifiers = {
    "true": True,
    "false": True,
    "null": True,
};

#! The tokens that end a value, after which an operator can come
/** @since %DataProvider 3.37
*/
const DpqlValueEndTokens = {
    DPQL_TOK_FIELD: True,
    DPQL_TOK_STRING: True,
    DPQL_TOK_NUMBER: True,
    DPQL_TOK_BOOLEAN: True,
    DPQL_TOK_NULL: True,
    DPQL_TOK_DATE: True,
    DPQL_TOK_BINARY: True,
    DPQL_TOK_LIST: True,
    DPQL_TOK_HASH: True,
    DPQL_TOK_REGEX: True,
    DPQL_TOK_TEMPLATE: True,
    DPQL_TOK_RPAREN: True,
    DPQL_TOK_RBRACKET: True,
    DPQL_TOK_RBRACE: True,
};

#! Maps token type codes to human-readable names
public const hash<string, string> DpqlTokenTypeNames = {
    DPQL_TOK_FIELD: "field",
    DPQL_TOK_STRING: "string",
    DPQL_TOK_NUMBER: "number",
    DPQL_TOK_BOOLEAN: "boolean",
    DPQL_TOK_NULL: "null",
    DPQL_TOK_IDENTIFIER: "identifier",
    DPQL_TOK_DATE: "date",
    DPQL_TOK_BINARY: "binary",
    DPQL_TOK_LIST: "list",
    DPQL_TOK_HASH: "hash",
    DPQL_TOK_OP_EQ: "==",
    DPQL_TOK_OP_NE: "!=",
    DPQL_TOK_OP_STRICT_EQ: "===",
    DPQL_TOK_OP_STRICT_NE: "!==",
    DPQL_TOK_OP_LT: "<",
    DPQL_TOK_OP_LE: "<=",
    DPQL_TOK_OP_GT: ">",
    DPQL_TOK_OP_GE: ">=",
    DPQL_TOK_OP_AND: "&&",
    DPQL_TOK_OP_OR: "||",
    DPQL_TOK_OP_NOT: "!",
    DPQL_TOK_OP_REGEX: "=~",
    DPQL_TOK_OP_NMATCH: "!~",
    DPQL_TOK_REGEX: "regex",
    DPQL_TOK_OP_PLUS: "+",
    DPQL_TOK_OP_MINUS: "-",
    DPQL_TOK_OP_MULTIPLY: "*",
    DPQL_TOK_OP_DIVIDE: "/",
    DPQL_TOK_OP_MOD: "%",
    DPQL_TOK_LPAREN: "(",
    DPQL_TOK_RPAREN: ")",
    DPQL_TOK_COMMA: ",",
    DPQL_TOK_LBRACKET: "[",
    DPQL_TOK_RBRACKET: "]",
    DPQL_TOK_LBRACE: "{",
    DPQL_TOK_RBRACE: "}",
    DPQL_TOK_RANGE: "..",
    DPQL_TOK_DOT: ".",
    DPQL_TOK_TEMPLATE: "template",
    DPQL_TOK_WHITESPACE: "whitespace",
    DPQL_TOK_NEWLINE: "newline",
    DPQL_TOK_WILDCARD: "wildcard",
    DPQL_TOK_EOF: "eof",
    DPQL_TOK_ERROR: "error",
};

/* The values of the bytes that the tokenizer looks for
*/
const DpqlByteParenOpen = 0x28;
const DpqlByteParenClose = 0x29;
const DpqlByteBraceOpen = 0x7b;
const DpqlByteBraceClose = 0x7d;
const DpqlByteBracketOpen = 0x5b;
const DpqlByteBracketClose = 0x5d;
const DpqlByteAt = 0x40;
const DpqlByteDollar = 0x24;
const DpqlByteSingleQuote = 0x27;
const DpqlByteDoubleQuote = 0x22;
const DpqlByteTilde = 0x7e;
const DpqlByteComma = 0x2c;
const DpqlByteEquals = 0x3d;
const DpqlByteExclamation = 0x21;
const DpqlByteLess = 0x3c;
const DpqlByteGreater = 0x3e;
const DpqlByteBackslash = 0x5c;
const DpqlByteUnderscore = 0x5f;
const DpqlByteSpace = 0x20;
const DpqlByteTab = 0x09;
const DpqlByteReturn = 0x0d;
const DpqlByteNewline = 0x0a;
const DpqlByteDot = 0x2e;
const DpqlByteStar = 0x2a;
const DpqlBytePlus = 0x2b;
const DpqlByteMinus = 0x2d;
const DpqlBytePercent = 0x25;
const DpqlByteSlash = 0x2f;
const DpqlByteAmpersand = 0x26;
const DpqlByteBar = 0x7c;
const DpqlByteColon = 0x3a;
const DpqlByteQuestion = 0x3f;
const DpqlByteLowerE = 0x65;
const DpqlByteUpperE = 0x45;
const DpqlByteLowerT = 0x74;
const DpqlByteUpperT = 0x54;
const DpqlByteLowerZ = 0x7a;
const DpqlByteUpperZ = 0x5a;
const DpqlByteZero = 0x30;
const DpqlByteNine = 0x39;

/* The classes of bytes in runs, as bits of the elements of DpqlByteClasses
*/
# a space, a tab or a carriage return
const DpqlClassBlank = 1;
# a digit
const DpqlClassDigit = 2;
# an ASCII letter
const DpqlClassLetter = 4;
# a hexadecimal digit
const DpqlClassHex = 8;
# an ASCII letter, a digit or "_"
const DpqlClassWord = 16;
# a character of the value of a template without braces
const DpqlClassTemplate = 32;
# a character of the type of a template
const DpqlClassTemplateType = 64;
# a character of the name of a template's context
const DpqlClassContext = 128;
# an option after a regular expression
const DpqlClassFlag = 256;

# The classes of each ASCII character; a byte of another character (0x80 and higher) is not in the list
const DpqlByteClasses = map (($1 == 0x20 || $1 == 0x09 || $1 == 0x0d) ? DpqlClassBlank : 0)
    | (chr($1) =~ /[0-9]/ ? DpqlClassDigit : 0)
    | (chr($1) =~ /[a-zA-Z]/ ? DpqlClassLetter : 0)
    | (chr($1) =~ /[0-9a-fA-F]/ ? DpqlClassHex : 0)
    | (chr($1) =~ /[a-zA-Z0-9_]/ ? DpqlClassWord : 0)
    | (chr($1) =~ /[a-zA-Z0-9_.*]/ ? DpqlClassTemplate : 0)
    | (chr($1) =~ /[a-zA-Z0-9_*<>]/ ? DpqlClassTemplateType : 0)
    | (chr($1) =~ /[a-zA-Z0-9_\-]/ ? DpqlClassContext : 0)
    | (chr($1) =~ /[gimsxuD]/ ? DpqlClassFlag : 0), xrange(0, 128);

/* The bytes that mean something to the reading ahead of a group in parentheses (DpqlTokenizer::readGroupAhead()), each
   outside of a string and a pattern; the list has an element for each value of a byte
*/
const list<bool> DpqlGroupBytes = map inlist($1, (DpqlByteParenOpen, DpqlByteParenClose, DpqlByteBraceOpen,
    DpqlByteBraceClose, DpqlByteBracketOpen, DpqlByteBracketClose, DpqlByteAt, DpqlByteDollar, DpqlByteSingleQuote,
    DpqlByteDoubleQuote, DpqlByteTilde, DpqlByteComma, DpqlByteEquals)), xrange(0, 256);

# The reading ahead of a group leaves a mark in each block of the text; a block has 2 to the power of this many bytes
const DpqlAheadBlockBits = 6;

/* A part of a group in parentheses that was read ahead: from one place of it to another one or to its end.

   A ',' or a '=' separates values only if no brace and no bracket is open, counted from the start of the group; a
   closing one without an opening one does not count.  A part does not know what is open where it starts, so it says how
   many can be open there; all "{" and "}" of a part have the same effect as "closed" times "}" and then "opened" times
   "{".

   A bracket counts after a field or a template reference only, which can come before the part: each value of brackets
   is there for a part without a reference before it (0) and for one with a reference before it (1).
*/
hashdecl DpqlGroupPart {
    # the byte offset where the part starts, if a mark is left there
    *int start;
    # the byte offset of the ")" that closes the group, if the part goes on to it
    *int close;
    int braces_closed = 0;
    int braces_opened = 0;
    int closed0 = 0;
    int opened0 = 0;
    int closed1 = 0;
    int opened1 = 0;
    # True if there is a field or a template reference in the part
    bool has_ref = False;
    # how many braces and brackets can be open where the part starts, for a separator in it to count: those of the last
    # separator, as each separator allows at least as many as the ones before it; NOTHING without one
    *int sep_braces0;
    *int sep_brackets0;
    *int sep_braces1;
    *int sep_brackets1;
}

#! DPQL Token information structure
/** This structure contains information about a single token including its type,
    value, and position in the source text.
*/
public hashdecl DpqlTokenInfo {
    #! Token type (one of the DPQL_TOK_* constants)
    int type;
    #! The actual text of the token
    string value;
    #! Line number where the token starts (1-based)
    int line;
    #! Column number where the token starts (1-based)
    int column;
    #! Line number where the token ends (1-based)
    int end_line;
    #! Column number where the token ends (1-based)
    int end_column;
}

#! DPQL Diagnostic message structure
/** Contains information about errors, warnings, or informational messages
    generated during tokenization or parsing.
*/
public hashdecl DpqlDiagnostic {
    #! Severity: "error", "warning", or "info"
    string severity;
    #! Human-readable message
    string message;
    #! Error code for categorization (e.g., "DPQL-E001")
    string code;
    #! Start line number (1-based)
    int line;
    #! Start column number (1-based)
    int column;
    #! End line number (1-based)
    int end_line;
    #! End column number (1-based)
    int end_column;
}

#! What a diagnostic says of an \c @ that no field name follows
const DpqlLoneFieldMarkerMessage = "An `@` names a field: pick one from the list, or remove the `@`.";

#! What a diagnostic says of a \c $ that no template follows
const DpqlLoneTemplateMarkerMessage = "A `$` starts a template: pick one from the list, or remove the `$`.";

#! What a diagnostic says of a template without what it refers to after its \c ':'
const DpqlUnfinishedTemplateMessage = "This template isn't finished: pick one from the list, or write what it "
    "refers to after the ':'.";

#! Tokenizer for DPQL (Data Provider Query Language) expressions
/** This class provides lexical analysis of DPQL query expressions, correctly handling:
    - Field references (\c \@field or <tt>\@\"field with spaces\"</tt>)
    - String literals (single and double quoted)
    - Numeric literals (integers, decimals, negative numbers)
    - Date literals (ISO-8601)
    - Binary literals (<tt>&lt;hex&gt;</tt>)
    - List literals (parse_to_qore_value format)
    - Hash literals (parse_to_qore_value format)
    - Boolean and null literals
    - Comparison operators (==, !=, <, <=, >, >=)
    - Logical operators (&&, ||, !)
    - Regex match operator (=~) and patterns
    - Keywords (between, and, in, true, false, null)

    @par Example:
    @code{.py}
DpqlTokenizer tok('@name == "John" && @age > 18');
while (!tok.atEnd()) {
    hash<DpqlTokenInfo> t = tok.next();
    printf("Token: type=%s value=%y line=%d col=%d\n",
        DpqlTokenTypeNames{t.type}, t.value, t.line, t.column);
}
    @endcode
*/
public class DpqlTokenizer {
    private {
        #! Input text
        string input;
        #! The input's UTF-8 bytes, for reading a whole character at a byte position
        binary input_bytes;
        #! Current position (byte index)
        /** Switched from a character index to a byte index in %Qore 3.0 to
            eliminate the O(N) UTF-8 walk that @c input[pos] performed on
            every call.  Hot paths use @ref Qore::zzz8stringzzz9::getByte()
            (O(1)).  Operators, keywords and function names are ASCII; a field name may hold any letter (see
            @ref isBareFieldName()), read a whole character at a time with @ref currentCodePoint(); UTF-8 inside
            string literals is preserved byte-for-byte through the scan. */
        int pos = 0;
        #! The offset after the last token that is not whitespace
        int token_end = 0;
        #! The offset after the last binary literal, if any
        *int binary_end;
        #! Current line number (1-based)
        int line = 1;
        #! Current column number (1-based), in characters: a UTF-8 continuation byte does not count
        int column = 1;
        #! Input length in bytes
        int len;
        #! Cached next token for peek()
        *hash<DpqlTokenInfo> peeked;
        #! Collected errors during tokenization
        list<hash<DpqlDiagnostic>> errors = ();
        #! Context flag: when True, '{' is a key accessor; when False, it's a hash literal
        bool in_field_ref_context = False;
        #! The byte position of a character that a diagnostic said cannot follow an \c @ or a \c $
        /** The character is then not reported again as a character that cannot be used; it is also the position of
            the character after a template's context name when the \c ':' is missing, which the diagnostic about the
            missing \c ':' covers
        */
        int named_char_pos = -1;

        #! The operators that are words, in lower case, as keys, with \c True for an infix and \c False for a prefix one
        *hash<string, bool> operator_words;
        #! True if the last token that is not whitespace ends a value, so that an operator can come next
        bool after_value = False;
        #! True if the last token that is not whitespace is the \c '.' before the name of a member
        bool after_dot = False;
        #! True if the last token that is not whitespace is an infix operator word, so that its operand comes next
        bool after_infix_word = False;
        #! True after a quoted field name that was not closed before the end of its line
        /** The field name's closing quote, written on a later line, pairs the quotes that follow it differently, so
            text in double quotes that is not closed at the end of the input is not reported again
        */
        bool field_quote_open = False;

        #! What was read ahead of each group: \c False if it is not closed, otherwise the whole group
        /** The key is the byte offset of the \c '('; see @ref readGroupAhead()
        */
        hash<string, auto> groups = {};
        #! What was read ahead from some places in groups: \c False if the group is not closed, or the rest of the group
        /** The key is the byte offset; see @ref readGroupAhead()
        */
        hash<string, auto> group_marks = {};
        #! The offsets after strings and patterns that were read ahead from some places in them
        /** The first key is the byte that closes them, the second one the byte offset; see @ref skipQuoted()
        */
        hash<string, hash<string, int>> quoted_ends = {};
    }

    private {
        #! The number of bytes that were read ahead of the current position to find the ends of groups, for tests
        int bytes_ahead = 0;
    }

    #! Creates a tokenizer for the given DPQL expression
    /** @param text the DPQL expression to tokenize.  Converted to UTF-8
        internally if necessary; the byte-indexed scan loop relies on the
        UTF-8 invariant that ASCII bytes (0x00..0x7F) only appear as
        themselves and never as part of a multi-byte sequence.  Source in
        UTF-16 / UTF-32 / other non-ASCII-compatible encodings would produce
        garbage tokens under byte-wise scanning, so we convert once up front.
        @param operator_words the operators that are words, in lower case, as keys, with \c True for an infix and
        \c False for a prefix operator (@ref DpqlParser::getOperatorWords()).  A \c '(' after a word is read as that of
        a function call or a group; after the word of an infix operator that follows a value, it starts a list literal
        if it would after an operator symbol:
        <tt>\@name containsAny ("a", "b")</tt> has a list as <tt>\@tags == ("a", "b")</tt> has, and
        <tt>\@name contains ("a")</tt> a group

        @since %DataProvider 3.37 added the \a operator_words parameter
    */
    constructor(string text, *hash<string, bool> operator_words) {
        self.operator_words = operator_words;
        input = text.encoding() == "UTF-8" ? text : convert_encoding(text, "UTF-8");
        input_bytes = binary(input);
        len = input.size();
    }

    #! Returns True if a key can be written without quotes in a key accessor (<tt>{key}</tt>)
    /** A bare key is an ASCII name that is not a keyword (\c true, \c false or \c null in any case); any other key,
        including an empty one, is written as a string (<tt>{&quot;true&quot;}</tt>, <tt>{&quot;key with spaces&quot;}</tt>,
        <tt>{&quot;123&quot;}</tt>)

        @param key the key

        @return True if the key can be written as <tt>{key}</tt>

        @since DataProvider 3.10.1
    */
    static bool isBareKey(string key) {
        return key =~ /\A[a-zA-Z_][a-zA-Z0-9_]*\z/ && !DpqlKeywordIdentifiers{key.lwr()};
    }

    #! Returns True if a field name can be written without quotes after \c @
    /** A bare field name starts with a letter (any script) or \c _, and goes on with letters, combining marks,
        digits and \c _; dots separate its segments, each non-empty: <tt>\@menge_bestätigt</tt>, <tt>\@größe</tt> and
        <tt>\@order.id</tt> are bare; a name with spaces or other characters, or one starting with a digit, is written
        <tt>\@\"...\"</tt>.

        @param name the field name

        @return True if the name can be written as <tt>\@name</tt>

        @since DataProvider 3.9
    */
    static bool isBareFieldName(string name) {
        return name =~ /\A[\p{L}_][\p{L}\p{M}\p{N}_]*(?:\.[\p{L}\p{M}\p{N}_]+)*\z/;
    }

    #! Returns True if a character is a space, a tab or a line break
    private static bool isSpaceChar(string ch) {
        return ch == " " || ch == "\t" || ch == "\r" || ch == "\n";
    }

    #! Returns True if a character can start a bare field name (a letter of any script, or \c _)
    private static bool isFieldStartChar(*string ch) {
        return exists ch && ch =~ /\A[\p{L}_]\z/;
    }

    #! Returns True if a character can continue a bare field name (a letter, combining mark, digit, or \c _)
    private static bool isFieldChar(*string ch) {
        return exists ch && ch =~ /\A[\p{L}\p{M}\p{N}_]\z/;
    }

    #! Returns the number of bytes of the UTF-8 character whose lead byte is given
    /** A byte that cannot start a UTF-8 character counts as one byte. */
    private static int utf8CharBytes(int b) {
        if (b < 0x80) {
            return 1;
        }
        if ((b & 0xe0) == 0xc0) {
            return 2;
        }
        if ((b & 0xf0) == 0xe0) {
            return 3;
        }
        if ((b & 0xf8) == 0xf0) {
            return 4;
        }
        return 1;
    }

    #! Returns the whole character at the current position, or NOTHING at the end of the input
    /** A character of several UTF-8 bytes is returned whole, so that it can be tested as a letter and said in a
        message; a byte that is not valid UTF-8 is returned as \c U+FFFD, never as a broken string.
    */
    private:internal *string currentCodePoint() {
        *int b = input_bytes[pos];
        if (!exists b) {
            return NOTHING;
        }
        if (b < 0x80) {
            return chr(b);
        }
        int n = utf8CharBytes(b);
        if (n == 1 || pos + n > len) {
            return "\ufffd";
        }
        try {
            return binary_to_string(input_bytes.substr(pos, n), "UTF-8");
        } catch (hash<ExceptionInfo> ex) {
            # an error that ended the work of the thread says nothing about the byte
            if (AbstractDataProviderType::isCheckEnded(ex.err)) {
                rethrow;
            }
            return "\ufffd";
        }
    }

    #! Returns the number of bytes of the character at the current position
    private:internal int currentCodePointBytes() {
        *int b = input_bytes[pos];
        if (!exists b) {
            return 0;
        }
        int n = utf8CharBytes(b);
        return pos + n > len ? 1 : n;
    }

    #! Returns True if at end of input
    /** @return True if no token is left to read: the input has been read, and no token has been peeked at, or the
        token peeked at is the end of the input (@ref DPQL_TOK_EOF)

        @since %DataProvider 3.11 True after the end of the input has been peeked at
    */
    bool atEnd() {
        return peeked ? peeked.type == DPQL_TOK_EOF : pos >= len;
    }

    #! Returns the next token without consuming it
    /** @return the next token, or a DPQL_TOK_EOF token if at end of input
    */
    hash<DpqlTokenInfo> peek() {
        if (!peeked) {
            peeked = scanToken();
        }
        return peeked;
    }

    #! Returns the next token and advances the position
    /** @return the next token, or a DPQL_TOK_EOF token if at end of input
    */
    hash<DpqlTokenInfo> next() {
        if (peeked) {
            hash<DpqlTokenInfo> result = peeked;
            delete peeked;
            return result;
        }
        return scanToken();
    }

    #! Returns the byte before the current position, whitespace skipped, or -1 if there is none
    /** Only whitespace is between the last token that is none and the current position
    */
    private:internal int previousByte() {
        for (int i = token_end - 1; i >= 0; --i) {
            int b = input_bytes[i];
            if (!isWhitespaceByte(b)) {
                return b;
            }
        }
        return -1;
    }

    #! Returns True if the text before the current position, whitespace skipped, ends a value
    /** After a value \c - is a subtraction and \c / a division.  A byte of a multi-byte character can only end a name
        there, and a \c > ends a value only if it closes a binary literal; otherwise it is the operator
    */
    private bool followsValue() {
        int prev = previousByte();
        if (prev < 0) {
            return False;
        }
        if (prev >= 0x80 || (DpqlByteClasses[prev] & DpqlClassWord)) {
            return True;
        }
        switch (prev) {
            case DpqlByteDoubleQuote:
            case DpqlByteSingleQuote:
            case DpqlByteParenClose:
            case DpqlByteBracketClose:
            case DpqlByteBraceClose:
                return True;

            case DpqlByteGreater:
                return followsBinaryLiteral();
        }
        return False;
    }

    #! Returns True if a \c '(' at the current position is that of a function call or follows a value
    /** The text before the current position, whitespace skipped, then ends a name, a string or a group
    */
    private:internal bool followsCallName() {
        int prev = previousByte();
        if (prev < 0) {
            return False;
        }
        if (prev >= 0x80 || (DpqlByteClasses[prev] & DpqlClassWord)) {
            return True;
        }
        switch (prev) {
            case DpqlByteAt:
            case DpqlByteDot:
            case DpqlByteSingleQuote:
            case DpqlByteDoubleQuote:
            case DpqlByteParenClose:
                return True;
        }
        return False;
    }

    #! Returns True if only whitespace is between the last binary literal and the current position
    private bool followsBinaryLiteral() {
        return exists binary_end && binary_end == token_end;
    }

    #! Peeks at the next identifier value after the current peeked token, skipping whitespace
    /** Scans the raw input without consuming tokens to check what identifier follows.
        Used by the parser for multi-keyword lookahead (e.g., "not in", "not between").

        @return the lowercase identifier string, or "" if no identifier follows

        @since DataProvider 3.3
    */
    string peekAheadSkipWhitespace() {
        # pos is already past the peeked token (scanToken advances pos)
        int start = skipWhitespaceBytes(pos);
        # Read identifier — ASCII letters and underscore
        int end = start;
        while (True) {
            end = skipClass(end, DpqlClassLetter);
            if (input_bytes[end] != DpqlByteUnderscore) {
                break;
            }
            ++end;
        }
        return getText(start, end).lwr();
    }

    #! Returns the next non-whitespace byte after the current peeked token, or -1 at end of input
    /** @since %DataProvider 3.80
    */
    int peekAheadNonWhitespaceByte() {
        int start = skipWhitespaceBytes(pos);
        bytes_ahead += (start < len ? start + 1 : len) - pos;
        return start < len ? input_bytes[start] : -1;
    }

    #! Returns True if the non-whitespace bytes after the current peeked token start with ASCII \a word followed by a non-word boundary
    /** @param word lowercase ASCII word to match

        @since %DataProvider 3.80
    */
    bool peekAheadIsWord(string word) {
        int start = skipWhitespaceBytes(pos);
        int wlen = word.size();
        if (start + wlen > len) {
            bytes_ahead += len - pos;
            return False;
        }
        for (int i = 0; i < wlen; ++i) {
            int b = input_bytes[start + i];
            if (b >= 0x41 && b <= 0x5a) {
                b += 0x20;
            }
            if (b != ord(word, i)) {
                bytes_ahead += (start + i + 1) - pos;
                return False;
            }
        }
        int end = start + wlen;
        if (end < len) {
            int nb = input_bytes[end];
            bytes_ahead += (end + 1) - pos;
            return nb >= 0x80 || !(DpqlByteClasses[nb] & DpqlClassWord);
        }
        bytes_ahead += end - pos;
        return True;
    }

    #! Returns True if the non-whitespace bytes after the current peeked token form an empty pair of parentheses \c ()
    /** @since %DataProvider 3.80
    */
    bool peekAheadIsEmptyParens() {
        int start = skipWhitespaceBytes(pos);
        if (start >= len || input_bytes[start] != DpqlByteParenOpen) {
            bytes_ahead += (start < len ? start + 1 : len) - pos;
            return False;
        }
        int close_pos = skipWhitespaceBytes(start + 1);
        bytes_ahead += (close_pos < len ? close_pos + 1 : len) - pos;
        return close_pos < len && input_bytes[close_pos] == DpqlByteParenClose;
    }

    #! Returns True if the non-whitespace bytes after the current peeked token start with an optional \c - and an ASCII digit
    /** @since %DataProvider 3.80
    */
    bool peekAheadIsSignedInt() {
        int start = skipWhitespaceBytes(pos);
        if (start >= len) {
            bytes_ahead += len - pos;
            return False;
        }
        int i = start;
        if (input_bytes[i] == DpqlByteMinus) {
            ++i;
            if (i >= len) {
                bytes_ahead += len - pos;
                return False;
            }
        }
        int b = input_bytes[i];
        bytes_ahead += (i + 1) - pos;
        return b < 0x80 && (DpqlByteClasses[b] & DpqlClassDigit) != 0;
    }

    #! Returns all tokens as a list (for syntax highlighting)
    /** @return a list of all tokens in the input
    */
    list<hash<DpqlTokenInfo>> getAllTokens() {
        list<hash<DpqlTokenInfo>> tokens = ();
        while (!atEnd()) {
            tokens += next();
        }
        return tokens;
    }

    #! Returns collected tokenization errors
    /** @return a list of diagnostic messages for any errors encountered
    */
    list<hash<DpqlDiagnostic>> getErrors() {
        return errors;
    }

    #! Returns the current line number
    int getLine() {
        return line;
    }

    #! Returns the current column number
    int getColumn() {
        return column;
    }

    #! Advances position by count bytes, updating line/column
    /** Newline tracking on byte 0x0A; UTF-8 continuation bytes never collide. */
    private:internal advance(int count = 1) {
        for (int i = 0; i < count && pos < len; ++i) {
            *int b = input_bytes[pos];
            if (!exists b) {
                break;
            }
            if (b == 0x0a) {
                ++line;
                column = 1;
            } else if ((b & 0xc0) != 0x80) {
                # a UTF-8 continuation byte is part of the character before it
                ++column;
            }
            ++pos;
        }
    }

    #! Returns the text between two byte offsets, byte for byte
    private:internal string getText(int start, int end) {
        return input_bytes.substr(start, end - start).toString("UTF-8");
    }

    #! Advances the position to a byte offset after ASCII text without a line break
    private:internal advanceAscii(int end) {
        column += end - pos;
        pos = end;
    }

    #! Advances the position to a byte offset, updating line and column, and returns the text up to it
    private:internal string take(int end) {
        string text = getText(pos, end);
        if (text.isDataAscii() && text.find("\n") < 0) {
            advanceAscii(end);
        } else {
            advance(end - pos);
        }
        return text;
    }

    #! Returns the byte offset after the bytes of a class that start at a byte offset
    private:internal int skipClass(int start, int byte_class) {
        int i = start;
        while (i < len) {
            int b = input_bytes[i];
            if (b >= 0x80 || !(DpqlByteClasses[b] & byte_class)) {
                break;
            }
            ++i;
        }
        return i;
    }

    #! Returns the token for ASCII text without a line break that starts at the current position, and advances
    private:internal hash<DpqlTokenInfo> takeToken(int type, string value) {
        int start_column = column;
        int size = value.size();
        pos += size;
        column += size;
        return <DpqlTokenInfo>{
            "type": type,
            "value": value,
            "line": line,
            "column": start_column,
            "end_line": line,
            "end_column": column,
        };
    }

    #! Returns the token for an operator, which ends a field reference with its accessors, and advances
    private:internal hash<DpqlTokenInfo> takeOperator(int type, string value) {
        in_field_ref_context = False;
        return takeToken(type, value);
    }

    #! Returns the error token for a character that is only the first one of an operator, and advances
    private:internal hash<DpqlTokenInfo> takeIncompleteOperator(string value, string message) {
        hash<DpqlTokenInfo> tok = takeOperator(DPQL_TOK_ERROR, value);
        addError(message, "DPQL-E004", tok.line, tok.column, line, column);
        return tok;
    }

    #! Creates a token with the given type and value
    private:internal hash<DpqlTokenInfo> makeToken(int type, string value, int start_line, int start_column) {
        return <DpqlTokenInfo>{
            "type": type,
            "value": value,
            "line": start_line,
            "column": start_column,
            "end_line": line,
            "end_column": column,
        };
    }

    #! Adds an error diagnostic
    private:internal addError(string message, string code, int start_line, int start_column,
            int end_line, int end_column) {
        errors += <DpqlDiagnostic>{
            "severity": "error",
            "message": message,
            "code": code,
            "line": start_line,
            "column": start_column,
            "end_line": end_line,
            "end_column": end_column,
        };
    }

    #! Scans the next token and records what it is for the tokens after it
    private:internal hash<DpqlTokenInfo> scanToken() {
        hash<DpqlTokenInfo> tok = readToken();
        if (tok.type == DPQL_TOK_WHITESPACE || tok.type == DPQL_TOK_NEWLINE) {
            return tok;
        }
        token_end = pos;
        if (tok.type == DPQL_TOK_IDENTIFIER && !after_dot) {
            string word = tok.value.lwr();
            if (after_value) {
                after_infix_word = operator_words{word} ?? False;
                # the value before "not between" is the first argument of the operator
                after_value = word == "not";
            } else {
                # any other word in the place of a value is one, or the name of a function
                after_infix_word = False;
                after_value = operator_words{word} ?? True;
            }
        } else {
            after_infix_word = False;
            # an error is in the place of a value unless it is an operator that is not complete
            after_value = after_dot || DpqlValueEndTokens{tok.type}
                || (tok.type == DPQL_TOK_ERROR && tok.value !~ /^[=&|]$/);
        }
        after_dot = tok.type == DPQL_TOK_DOT;
        return tok;
    }

    #! Reads the next token of the text
    private:internal hash<DpqlTokenInfo> readToken() {
        if (pos >= len) {
            return makeToken(DPQL_TOK_EOF, "", line, column);
        }

        int c = input_bytes[pos];
        switch (c) {
            case DpqlByteSpace:
            case DpqlByteTab:
            case DpqlByteReturn: {
                int end = skipClass(pos + 1, DpqlClassBlank);
                return takeToken(DPQL_TOK_WHITESPACE, getText(pos, end));
            }

            case DpqlByteNewline: {
                int start_line = line;
                int start_column = column;
                advance();
                return makeToken(DPQL_TOK_NEWLINE, "\n", start_line, start_column);
            }

            case DpqlByteComma:
                # Reset field ref context on comma so that subsequent { is a hash literal
                # e.g., in "@a, {b=1}" the {b=1} should be a hash, not a key accessor
                return takeOperator(DPQL_TOK_COMMA, ",");

            # Field reference - sets context for accessor parsing
            case DpqlByteAt: {
                hash<DpqlTokenInfo> tok = scanFieldRef();
                in_field_ref_context = True;
                return tok;
            }

            case DpqlByteSingleQuote:
            case DpqlByteDoubleQuote:
                in_field_ref_context = False;
                return scanString(c);

            # Operators - reset field ref context since operators end accessor chains
            case DpqlByteEquals:
                switch (input_bytes[pos + 1]) {
                    case DpqlByteEquals:
                        return input_bytes[pos + 2] == DpqlByteEquals
                            ? takeOperator(DPQL_TOK_OP_STRICT_EQ, "===")
                            : takeOperator(DPQL_TOK_OP_EQ, "==");
                    case DpqlByteTilde:
                        return takeOperator(DPQL_TOK_OP_REGEX, "=~");
                }
                # Single = is not valid in DPQL
                return takeIncompleteOperator("=", "Use '==' to compare: a single '=' isn't an operator.");

            case DpqlByteExclamation:
                switch (input_bytes[pos + 1]) {
                    case DpqlByteEquals:
                        return input_bytes[pos + 2] == DpqlByteEquals
                            ? takeOperator(DPQL_TOK_OP_STRICT_NE, "!==")
                            : takeOperator(DPQL_TOK_OP_NE, "!=");
                    case DpqlByteTilde:
                        return takeOperator(DPQL_TOK_OP_NMATCH, "!~");
                }
                # Single ! is logical NOT
                return takeOperator(DPQL_TOK_OP_NOT, "!");

            case DpqlByteAmpersand:
                if (input_bytes[pos + 1] == DpqlByteAmpersand) {
                    return takeOperator(DPQL_TOK_OP_AND, "&&");
                }
                # Single & is invalid
                return takeIncompleteOperator("&",
                    "Use '&&' to join two conditions: a single '&' isn't an operator.");

            case DpqlByteBar:
                if (input_bytes[pos + 1] == DpqlByteBar) {
                    return takeOperator(DPQL_TOK_OP_OR, "||");
                }
                # Single | is invalid
                return takeIncompleteOperator("|",
                    "Use '||' to join two conditions: a single '|' isn't an operator.");

            case DpqlByteLess:
                in_field_ref_context = False;
                if (input_bytes[pos + 1] == DpqlByteEquals) {
                    return takeToken(DPQL_TOK_OP_LE, "<=");
                }
                if (looksLikeBinaryLiteral()) {
                    return scanBinaryLiteral();
                }
                return takeToken(DPQL_TOK_OP_LT, "<");

            case DpqlByteGreater:
                return input_bytes[pos + 1] == DpqlByteEquals
                    ? takeOperator(DPQL_TOK_OP_GE, ">=")
                    : takeOperator(DPQL_TOK_OP_GT, ">");

            case DpqlByteParenOpen: {
                in_field_ref_context = False;
                # a byte of a multi-byte character can only end a name (an identifier may hold any letter), so a group
                # after one is a call's, as after an ASCII letter; the word before the operand of an infix operator is
                # the operator, not the name of a function
                if ((after_infix_word || !followsCallName()) && looksLikeListLiteral()) {
                    return scanListLiteral();
                }
                return takeToken(DPQL_TOK_LPAREN, "(");
            }

            case DpqlByteParenClose:
                return takeOperator(DPQL_TOK_RPAREN, ")");

            # Left bracket - index/slice accessor; stay in field ref context until ] is found
            case DpqlByteBracketOpen:
                return takeToken(DPQL_TOK_LBRACKET, "[");

            # Right bracket - end of index/slice accessor; after ], we can still have more accessors
            case DpqlByteBracketClose:
                in_field_ref_context = True;
                return takeToken(DPQL_TOK_RBRACKET, "]");

            # Brace handling - context sensitive: a key accessor or a hash literal
            case DpqlByteBraceOpen:
                return in_field_ref_context ? takeToken(DPQL_TOK_LBRACE, "{") : scanHashLiteral();

            # Right brace - end of key accessor; after }, we can still have more accessors
            case DpqlByteBraceClose:
                in_field_ref_context = True;
                return takeToken(DPQL_TOK_RBRACE, "}");

            case DpqlByteDot:
                # Range operator (..) - must check before dot
                if (input_bytes[pos + 1] == DpqlByteDot) {
                    return takeToken(DPQL_TOK_RANGE, "..");
                }
                # Dot - member access after accessor
                if (in_field_ref_context) {
                    return takeToken(DPQL_TOK_DOT, ".");
                }
                break;

            # Arithmetic operators: +, -, *, /, %
            # - and / are context-sensitive: after a value they are operators; otherwise - is a negative number prefix
            # and / starts a regex
            case DpqlByteStar:
                # A '*' alone in an index or key accessor is a wildcard, as in @orders[*] or @prices{*}; the field
                # reference context is kept, as after the other accessor tokens
                if (in_field_ref_context) {
                    int prev = previousByte();
                    if (prev == DpqlByteBracketOpen || prev == DpqlByteBraceOpen) {
                        return takeToken(DPQL_TOK_WILDCARD, "*");
                    }
                }
                return takeOperator(DPQL_TOK_OP_MULTIPLY, "*");

            case DpqlBytePlus:
                return takeOperator(DPQL_TOK_OP_PLUS, "+");

            case DpqlBytePercent:
                return takeOperator(DPQL_TOK_OP_MOD, "%");

            case DpqlByteSlash:
                return followsValue() ? takeOperator(DPQL_TOK_OP_DIVIDE, "/") : scanRegex();

            case DpqlByteMinus: {
                if (followsValue()) {
                    return takeOperator(DPQL_TOK_OP_MINUS, "-");
                }
                int b = input_bytes[pos + 1] ?? 0;
                if (b >= DpqlByteZero && b <= DpqlByteNine) {
                    return scanNumber();
                }
                break;
            }

            # Template reference ($context:value)
            case DpqlByteDollar:
                in_field_ref_context = False;
                return scanTemplateRef();

            default: {
                int classes = c < 0x80 ? DpqlByteClasses[c] : 0;
                if (classes & DpqlClassDigit) {
                    # Date literal (YYYY-MM-DD with optional time)
                    return looksLikeDateLiteral() ? scanDateLiteral() : scanNumber();
                }
                # Identifier (function names, keywords, and an accessor's key after a dot, which may be in any script)
                if ((classes & DpqlClassWord) || (c >= 0x80 && isFieldStartChar(currentCodePoint()))) {
                    # Only reset field-ref context if NOT in an accessor chain (i.e., not after a dot)
                    # This allows expressions like "@data[0].user.name" to keep context across "user"
                    if (in_field_ref_context && previousByte() != DpqlByteDot) {
                        in_field_ref_context = False;
                    }
                    return scanIdentifier();
                }
            }
        }

        # Unknown character: the whole character, never one byte of it, so that the message is valid text; a
        # character that a diagnostic has named already, as one that cannot follow an @ or a $, is not reported again
        int start_line = line;
        int start_column = column;
        string ch = currentCodePoint();
        bool named = pos == named_char_pos;
        advance(currentCodePointBytes());
        if (!named) {
            addError(sprintf("'%s' can't be used here: remove it, or put it in quotes to make it text.", ch),
                "DPQL-E001", start_line, start_column, line, column);
        }
        return makeToken(DPQL_TOK_ERROR, ch, start_line, start_column);
    }

    #! Scans a field reference (\c \@field or <tt>\@\"quoted\"</tt>)
    private:internal hash<DpqlTokenInfo> scanFieldRef() {
        int start = pos;
        int start_line = line;
        int start_column = column;
        *int c = input_bytes[start + 1];

        if (!exists c) {
            advance();
            addError(DpqlLoneFieldMarkerMessage, "DPQL-E003",
                start_line, start_column, line, column);
            return makeToken(DPQL_TOK_ERROR, "@", start_line, start_column);
        }

        # Quoted field name
        if (c == DpqlByteDoubleQuote) {
            int i = start + 2;
            while (i < len) {
                int b = input_bytes[i];
                if (b == DpqlByteDoubleQuote) {
                    return makeToken(DPQL_TOK_FIELD, take(i + 1), start_line, start_column);
                }
                if (b == DpqlByteNewline) {
                    string value = take(i);
                    # Newline in field name is invalid
                    addError("A field name can't go on to the next line: add the closing '\"' before the line "
                        "ends.", "DPQL-E003",
                        start_line, start_column, line, column);
                    field_quote_open = True;
                    return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
                }
                # an escaped character does not end the name
                i += b == DpqlByteBackslash ? 2 : 1;
            }
            string value = take(len);
            # Reached end without closing quote
            addError("This field name has no closing '\"': add one after the name.", "DPQL-E003",
                start_line, start_column, line, column);
            return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
        }

        # Unquoted field name: letters of any script, combining marks, digits, _ and dots (isBareFieldName()),
        # read a whole character at a time
        advance();  # skip @
        if (c < 0x80 ? ((DpqlByteClasses[c] & DpqlClassWord) && !(DpqlByteClasses[c] & DpqlClassDigit))
            : isFieldStartChar(currentCodePoint())) {
            while (pos < len) {
                int b = input_bytes[pos];
                if (b == DpqlByteDot) {
                    # Don't allow consecutive dots (e.g., @user..name)
                    if (input_bytes[pos - 1] == DpqlByteDot) {
                        break;
                    }
                    advanceAscii(pos + 1);
                } else if (b < 0x80) {
                    int end = skipClass(pos, DpqlClassWord);
                    if (end == pos) {
                        break;
                    }
                    advanceAscii(end);
                } else {
                    if (!isFieldChar(currentCodePoint())) {
                        break;
                    }
                    advance(currentCodePointBytes());
                }
            }
            # Strip the trailing dot - it is not part of the field name
            # (e.g., "@user." should tokenize as field "@user" followed by dot)
            if (input_bytes[pos - 1] == DpqlByteDot) {
                --pos;
                --column;
            }
            return makeToken(DPQL_TOK_FIELD, getText(start, pos), start_line, start_column);
        }

        # Invalid field reference: an @ followed by a space is an @ on its own
        string next = currentCodePoint();
        if (!isSpaceChar(next)) {
            named_char_pos = pos;
        }
        addError(isSpaceChar(next)
                ? DpqlLoneFieldMarkerMessage
                : sprintf("'%s' can't follow an `@`: pick a field from the list, or remove the `@`.", next),
            "DPQL-E003", start_line, start_column, line, column);
        return makeToken(DPQL_TOK_ERROR, "@", start_line, start_column);
    }

    #! Scans a template reference ($context:value, $context:{bracketed}, $context:value::type)
    /** Template references follow the pattern:
        - \c $context:value — simple template
        - \c $context:{value} — bracketed value (allows special chars)
        - \c $context:value::type — with type assertion
        - \c $context:A??{$ctx:B} — fallback syntax (passed through raw)

        @return a DPQL_TOK_TEMPLATE token with the raw template text as the value

        @since DataProvider 3.3
    */
    private:internal hash<DpqlTokenInfo> scanTemplateRef() {
        int start = pos;
        int start_line = line;
        int start_column = column;
        advance();  # skip $

        if (pos >= len) {
            addError(DpqlLoneTemplateMarkerMessage, "DPQL-E030",
                start_line, start_column, line, column);
            return makeToken(DPQL_TOK_ERROR, "$", start_line, start_column);
        }

        # Context identifier: letters, digits, underscores, hyphens (for qore-expr etc.)
        int c = input_bytes[pos];
        if (c >= 0x80 || !(DpqlByteClasses[c] & DpqlClassWord) || (DpqlByteClasses[c] & DpqlClassDigit)) {
            # the whole character, never one byte of it, so that the message is valid text; a $ followed by a space
            # is a $ on its own
            string next = currentCodePoint();
            if (!isSpaceChar(next)) {
                named_char_pos = pos;
            }
            addError(isSpaceChar(next)
                    ? DpqlLoneTemplateMarkerMessage
                    : sprintf("'%s' can't follow a `$`: pick a template from the list, or remove the `$`.", next),
                "DPQL-E031", start_line, start_column, line, column);
            return makeToken(DPQL_TOK_ERROR, "$", start_line, start_column);
        }
        advanceAscii(skipClass(pos, DpqlClassContext));

        # Expect ':' separator
        if (input_bytes[pos] != DpqlByteColon) {
            string value = getText(start, pos);
            # the diagnostic covers the character written where the ':' is missing
            if (pos < len && !isSpaceChar(currentCodePoint())) {
                named_char_pos = pos;
            }
            addError(sprintf("This template needs a ':' after `%s`: pick one from the list, or remove the `$`.",
                    value),
                "DPQL-E032", start_line, start_column, line, column);
            return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
        }
        int value_start = pos + 1;

        # the value of the template, and what starts with it
        int end = value_start;
        if (input_bytes[end] == DpqlByteBraceOpen) {
            # Bracketed value: $context:{...}
            *int close = findClosingByte(end, DpqlByteBraceClose, True);
            if (!exists close) {
                string value = getText(start, len);
                advance(len - pos);
                addError("This template's '{' isn't closed: add a '}' after what it refers to.", "DPQL-E034",
                    start_line, start_column, line, column);
                return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
            }
            end = close + 1;
        } else {
            # Unbracketed value: alphanumeric, dots, underscores, *, and ??{...} fallback
            while (True) {
                end = skipClass(end, DpqlClassTemplate);
                if (input_bytes[end] != DpqlByteQuestion || input_bytes[end + 1] != DpqlByteQuestion) {
                    break;
                }
                end += 2;
                if (input_bytes[end] == DpqlByteBraceOpen) {
                    *int close = findClosingByte(end, DpqlByteBraceClose, True);
                    end = exists close ? close + 1 : len;
                }
            }
        }
        bool empty = end == value_start;

        # Check for optional ::type suffix: alphanumeric, *, <, >
        if (value_start < len && input_bytes[end] == DpqlByteColon && input_bytes[end + 1] == DpqlByteColon) {
            end = skipClass(end + 2, DpqlClassTemplateType);
        }

        string value = getText(start, end);
        advance(end - pos);

        # a template without what it refers to is not finished, wherever it is (ex: "$local: == 1"); a type written
        # after the missing value ("$local:::int") is part of the template that is reported
        if (empty) {
            addError(DpqlUnfinishedTemplateMessage, "DPQL-E033", start_line, start_column, line, column);
            return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
        }

        return makeToken(DPQL_TOK_TEMPLATE, value, start_line, start_column);
    }

    #! Returns the offset of the byte that closes a group, or NOTHING if the group isn't closed
    /** Strings in quotes are skipped, with backslash escapes inside them

        @param start the byte offset of the byte that opens the group
        @param closing the byte that closes it
        @param escapes True if a backslash outside strings escapes the next character
    */
    private:internal *int findClosingByte(int start, int closing, bool escapes) {
        int opening = input_bytes[start];
        int depth = 1;
        int i = start + 1;
        while (i < len) {
            int b = input_bytes[i];
            if (b == DpqlByteSingleQuote || b == DpqlByteDoubleQuote) {
                *int close = findQuote(i + 1, b);
                if (!exists close) {
                    return;
                }
                i = close;
            } else if (b == closing) {
                if (!--depth) {
                    return i;
                }
            } else if (b == opening) {
                ++depth;
            } else if (escapes && b == DpqlByteBackslash) {
                ++i;
            }
            ++i;
        }
    }

    #! Returns the offset of the next quote that no backslash escapes, or NOTHING if there is none
    private:internal *int findQuote(int start, int quote) {
        int i = start;
        while (i < len) {
            int b = input_bytes[i];
            if (b == quote) {
                return i;
            }
            i += b == DpqlByteBackslash ? 2 : 1;
        }
    }

    #! Scans a string literal
    private:internal hash<DpqlTokenInfo> scanString(int quote) {
        int start_line = line;
        int start_column = column;
        # a string can go on to the next line
        *int close = findQuote(pos + 1, quote);
        if (exists close) {
            return makeToken(DPQL_TOK_STRING, take(close + 1), start_line, start_column);
        }
        string value = take(len);

        # Reached end without closing quote; the closing quote of a field name written on the next line is not text
        # that is reported again
        if (!(field_quote_open && quote == DpqlByteDoubleQuote)) {
            addError(sprintf("This text has no closing quote (%s): add one at its end.", chr(quote)), "DPQL-E002",
                start_line, start_column, line, column);
        }
        return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
    }

    #! Scans a numeric literal
    private:internal hash<DpqlTokenInfo> scanNumber() {
        int start = pos;
        int start_line = line;
        int start_column = column;

        # the first byte is a digit or the sign
        int end = skipClass(start + 1, DpqlClassDigit);

        # Decimal part
        if (input_bytes[end] == DpqlByteDot) {
            int fraction_end = skipClass(end + 1, DpqlClassDigit);
            if (fraction_end > end + 1) {
                end = fraction_end;
            }
        }

        # Exponent part (optional)
        *int b = input_bytes[end];
        if (b == DpqlByteLowerE || b == DpqlByteUpperE) {
            int exp_start = end + 1;
            b = input_bytes[exp_start];
            if (b == DpqlBytePlus || b == DpqlByteMinus) {
                ++exp_start;
            }
            int exp_end = skipClass(exp_start, DpqlClassDigit);
            if (exp_end == exp_start) {
                # Invalid exponent: it is read, but it is not part of the number
                string value = getText(start, end);
                string exp = getText(end, exp_end);
                advanceAscii(exp_end);
                addError(sprintf("This number isn't finished: write digits after the '%s', or remove the '%s'.",
                    exp, exp), "DPQL-E001", start_line, start_column, line, column);
                return makeToken(DPQL_TOK_NUMBER, value, start_line, start_column);
            }
            end = exp_end;
        }
        return takeToken(DPQL_TOK_NUMBER, getText(start, end));
    }

    #! Scans an identifier (keyword or function name)
    /** Supports hyphenated identifiers (e.g. \c ends-with, \c starts-with, \c list-contains)
        by treating \c - followed by a letter as part of the identifier.  A \c - followed by
        a digit or whitespace is left for the caller to handle as a minus operator.
    */
    private:internal hash<DpqlTokenInfo> scanIdentifier() {
        int start = pos;
        int start_line = line;
        int start_column = column;

        while (pos < len) {
            int b = input_bytes[pos];
            if (b >= 0x80) {
                if (!isFieldChar(currentCodePoint())) {
                    break;
                }
                # a letter of another script, read whole
                advance(currentCodePointBytes());
                continue;
            }
            int end = skipClass(pos, DpqlClassWord);
            if (end == pos) {
                # Hyphenated identifier: treat '-' followed by a letter as part of the name
                if (b != DpqlByteMinus || skipClass(pos + 1, DpqlClassLetter) == pos + 1) {
                    break;
                }
                end = pos + 1;
            }
            advanceAscii(end);
        }
        string value = getText(start, pos);

        # Check for keywords (DpqlKeywordIdentifiers)
        switch (value.lwr()) {
            case "true":
            case "false":
                return makeToken(DPQL_TOK_BOOLEAN, value, start_line, start_column);

            case "null":
                return makeToken(DPQL_TOK_NULL, value, start_line, start_column);

            default:
                # Regular identifier (between, and, in, or function name)
                return makeToken(DPQL_TOK_IDENTIFIER, value, start_line, start_column);
        }
    }

    #! Scans a regex pattern (/pattern/flags)
    private:internal hash<DpqlTokenInfo> scanRegex() {
        int start_line = line;
        int start_column = column;

        int i = pos + 1;  # skip opening /
        while (i < len) {
            int b = input_bytes[i];
            if (b == DpqlByteSlash) {
                # with the optional flags
                return makeToken(DPQL_TOK_REGEX, take(skipClass(i + 1, DpqlClassFlag)), start_line, start_column);
            }
            if (b == DpqlByteNewline) {
                string value = take(i);
                # Newline in regex is invalid
                addError("A pattern can't go on to the next line: add the closing '/' before the line ends.",
                    "DPQL-E009", start_line, start_column, line, column);
                return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
            }
            # an escaped character does not end the pattern
            i += b == DpqlByteBackslash ? 2 : 1;
        }
        string value = take(len);

        # Reached end without closing /
        addError("This pattern has no closing '/': add one at its end, such as /abc/.", "DPQL-E009",
            start_line, start_column, line, column);
        return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
    }

    #! Returns True if the next token is a list literal
    /** A parenthesized group with a top-level delimiter is a list literal unless it opens with a prefix
        expression operator (ex: <tt>(count \@age > 28, \@users)</tt>); the operator's arguments are separated
        by commas, so the group is a grouped expression and is tokenized normally.
    */
    private bool looksLikeListLiteral() {
        if (startsWithPrefixOperator(pos + 1)) {
            return False;
        }

        # "()" is the empty list, the only text that DPQL has for it; parse_to_qore_value() reads "()" as an empty list,
        # but a group with whitespace between its parentheses as nothing, so only "()" is a list literal
        if (input_bytes[pos + 1] == DpqlByteParenClose) {
            return True;
        }

        if (!exists groups{pos}) {
            readGroupAhead(pos);
        }
        auto group = groups{pos};
        return group && exists group.sep_braces0;
    }

    #! Reads a group in parentheses ahead and keeps what it finds for it and for the groups in it
    /** The text of a string and of a pattern after an operator is skipped.  A group has a separator at its top level if
        a \c ',' or a \c '=' that is no part of an operator is outside of all braces and accessor brackets in it.

        A tokenizer asks this for each \c '(' that it comes to, and a group that is not closed goes on to the end of the
        text.  So that no part of the text is read again for each of them, the groups inside the group are kept with it.
        This is not enough where the tokenizer reads the text otherwise than this method did, as after a quote in a
        pattern without a space before it: the reading then starts again at a \c '(' that was in a string before.  Two
        readings that are outside of a string at the same place agree from there on, so the first place in each block
        of 64 bytes where a reading is outside of a string is kept as well, and a later one ends there.  The same is
        done for the two kinds of strings and for patterns (skipQuoted()).  As a reading is outside of a string, in one
        of the two kinds of strings or in a pattern, there is a fixed limit for the number of times that a byte is read.

        @param start the byte offset of the \c '('
    */
    private:internal readGroupAhead(int start) {
        # the groups around the one that is read, each as the offset of its "(" and the parts read so far, and only as
        # the offset if nothing in it has an effect
        list<auto> outer = ();
        int open = start;
        list<hash<DpqlGroupPart>> parts = ();
        hash<DpqlGroupPart> part();
        bool plain = True;
        # the block of the last place that is kept for this group: a group in it that ends in a later block does not
        # change it, as no place of this group is kept there yet
        int block = start >> DpqlAheadBlockBits;
        int i = start + 1;
        while (True) {
            while (i < len && !DpqlGroupBytes[input_bytes[i]]) {
                ++i;
                ++bytes_ahead;
            }
            # what is left of the group: False if it is not closed
            auto rest;
            if (i >= len) {
                rest = False;
            } else {
                ++bytes_ahead;
                if ((i >> DpqlAheadBlockBits) != block) {
                    block = i >> DpqlAheadBlockBits;
                    rest = group_marks{i};
                    if (!exists rest) {
                        if (!plain || exists part.start) {
                            parts += part;
                        }
                        part = <DpqlGroupPart>{"start": i};
                        plain = False;
                    }
                }
            }
            if (!exists rest) {
                switch (input_bytes[i]) {
                    case DpqlByteParenClose:
                        rest = <DpqlGroupPart>{"close": i};
                        break;

                    case DpqlByteParenOpen: {
                        auto group = groups{i};
                        if (!exists group) {
                            outer += plain && !parts
                                ? open
                                : {"open": open, "parts": parts, "part": part, "block": block};
                            open = i;
                            parts = ();
                            part = new hash<DpqlGroupPart>();
                            plain = True;
                            ++i;
                            continue;
                        }
                        if (!group) {
                            rest = False;
                            break;
                        }
                        part = joinGroupParts(part, getGroupEffect(group));
                        plain = False;
                        i = group.close + 1;
                        continue;
                    }

                    case DpqlByteSingleQuote:
                    case DpqlByteDoubleQuote:
                        i = skipQuoted(i + 1, input_bytes[i]);
                        continue;

                    case DpqlByteTilde:
                        # whitespace must follow the operator, as "=~/" is also a key with a value that starts with
                        # "~/" in a literal (ex: "(dir=~/a,log=~/b)")
                        if ((i + 1) < len && isWhitespaceByte(input_bytes[i + 1])
                            && inlist(input_bytes[i - 1], (DpqlByteEquals, DpqlByteExclamation))) {
                            i = skipRegex(i + 1);
                        } else {
                            ++i;
                        }
                        continue;

                    default:
                        readGroupByte(\part, i);
                        plain = False;
                        ++i;
                        continue;
                }
            }

            if (!rest) {
                # the group and all groups around it go on to the end of the text
                while (True) {
                    groups{open} = False;
                    if (exists part.start) {
                        group_marks{part.start} = False;
                    }
                    map group_marks{$1.start} = False, parts, exists $1.start;
                    if (!outer) {
                        return;
                    }
                    auto o = pop outer;
                    if (o.typeCode() == NT_INT) {
                        open = o;
                        parts = ();
                        part = new hash<DpqlGroupPart>();
                    } else {
                        open = o.open;
                        parts = o.parts;
                        part = o.part;
                    }
                }
            }

            # the group is closed
            int close = rest.close;
            hash<DpqlGroupPart> group = joinGroupParts(part, rest);
            while (True) {
                if (exists group.start) {
                    group_marks{group.start} = group;
                }
                if (!parts) {
                    break;
                }
                group = joinGroupParts(pop parts, group);
            }
            groups{open} = group;
            i = close + 1;
            if (!outer) {
                return;
            }
            auto o = pop outer;
            if (o.typeCode() == NT_INT) {
                open = o;
                block = open >> DpqlAheadBlockBits;
                part = getGroupEffect(group);
            } else {
                open = o.open;
                block = o.block;
                parts = o.parts;
                part = joinGroupParts(o.part, getGroupEffect(group));
            }
            plain = False;
        }
    }

    #! Adds a byte of a group that is no parenthesis and no quote to a part of the group
    /** @param part the part of the group read so far
        @param i the byte offset
    */
    private:internal readGroupByte(reference<hash<DpqlGroupPart>> part, int i) {
        switch (input_bytes[i]) {
            case DpqlByteBraceOpen:
                ++part.braces_opened;
                break;

            case DpqlByteBraceClose:
                if (part.braces_opened) {
                    --part.braces_opened;
                } else {
                    ++part.braces_closed;
                }
                break;

            case DpqlByteAt:
            case DpqlByteDollar:
                if (!isWordByte(input_bytes[i - 1])) {
                    part.has_ref = True;
                }
                break;

            case DpqlByteBracketOpen:
                # accessors are only looked for after a reference, so that the brackets of a literal, such as "([1,2])",
                # are not taken for an accessor; a "," between the brackets of one separates its items (ex: @x[0,1])
                if (part.has_ref) {
                    ++part.opened0;
                }
                ++part.opened1;
                break;

            case DpqlByteBracketClose:
                if (part.opened0) {
                    --part.opened0;
                } else {
                    ++part.closed0;
                }
                if (part.opened1) {
                    --part.opened1;
                } else {
                    ++part.closed1;
                }
                break;

            case DpqlByteEquals: {
                *int b = input_bytes[i + 1];
                if (b == DpqlByteEquals || b == DpqlByteTilde) {
                    break;
                }
                b = input_bytes[i - 1];
                if (b == DpqlByteExclamation || b == DpqlByteEquals || b == DpqlByteLess || b == DpqlByteGreater) {
                    break;
                }
                addGroupSeparator(\part);
                break;
            }

            case DpqlByteComma:
                addGroupSeparator(\part);
                break;
        }
    }

    #! Adds a separator at the end of a part of a group
    private:internal static addGroupSeparator(reference<hash<DpqlGroupPart>> part) {
        if (part.braces_opened) {
            return;
        }
        if (!part.opened0) {
            part.sep_braces0 = part.braces_closed;
            part.sep_brackets0 = part.closed0;
        }
        if (!part.opened1) {
            part.sep_braces1 = part.braces_closed;
            part.sep_brackets1 = part.closed1;
        }
    }

    #! Returns what a whole group is for the group around it: its separators are none of that one
    private:internal static hash<DpqlGroupPart> getGroupEffect(hash<DpqlGroupPart> group) {
        remove group.start;
        remove group.close;
        remove group.sep_braces0;
        remove group.sep_brackets0;
        remove group.sep_braces1;
        remove group.sep_brackets1;
        return group;
    }

    #! Returns the part of a group that two parts next to each other make
    /** @param a the first part
        @param b the part after it

        @return the part that both make; it starts where the first one starts
    */
    private:internal static hash<DpqlGroupPart> joinGroupParts(hash<DpqlGroupPart> a, hash<DpqlGroupPart> b) {
        hash<DpqlGroupPart> rv = a;
        rv.close = b.close;
        rv.has_ref = a.has_ref || b.has_ref;
        joinOpened(\rv.braces_closed, \rv.braces_opened, b.braces_closed, b.braces_opened);
        # brackets count in the second part if a reference is before it, which can be in the first one
        if (a.has_ref) {
            joinOpened(\rv.closed0, \rv.opened0, b.closed1, b.opened1);
        } else {
            joinOpened(\rv.closed0, \rv.opened0, b.closed0, b.opened0);
        }
        joinOpened(\rv.closed1, \rv.opened1, b.closed1, b.opened1);
        # a separator of the second part counts for as many open braces and brackets as are left of them at its start
        *int braces = a.has_ref ? b.sep_braces1 : b.sep_braces0;
        *int brackets = a.has_ref ? b.sep_brackets1 : b.sep_brackets0;
        if (exists braces && a.braces_opened <= braces && a.opened0 <= brackets) {
            rv.sep_braces0 = braces - a.braces_opened + a.braces_closed;
            rv.sep_brackets0 = brackets - a.opened0 + a.closed0;
        }
        if (exists b.sep_braces1 && a.braces_opened <= b.sep_braces1 && a.opened1 <= b.sep_brackets1) {
            rv.sep_braces1 = b.sep_braces1 - a.braces_opened + a.braces_closed;
            rv.sep_brackets1 = b.sep_brackets1 - a.opened1 + a.closed1;
        }
        return rv;
    }

    #! Adds the closing and then the opening ones of a second part to those of a first part
    private:internal static joinOpened(reference<int> closed, reference<int> opened, int closed_after,
            int opened_after) {
        if (opened >= closed_after) {
            opened += opened_after - closed_after;
        } else {
            closed += closed_after - opened;
            opened = opened_after;
        }
    }

    #! Reads a string or a pattern ahead: returns the offset after it, or after the end of the text if it isn't closed
    /** Two readings that come to the same byte of a string of the same kind agree on its end, so the end is kept for
        the first byte in each block of 64 bytes that a reading comes to.  This byte is the first or the second one of
        the block, as an escaped byte is skipped.

        @param start the byte offset after the byte that opens it
        @param closing the byte that closes it, unless a backslash is before it
    */
    private:internal int skipQuoted(int start, int closing) {
        list<int> marks = ();
        int block = start >> DpqlAheadBlockBits;
        int end = len + 1;
        int i = start;
        while (i < len) {
            if ((i >> DpqlAheadBlockBits) != block) {
                if (*int known = quoted_ends{closing}{i}) {
                    end = known;
                    break;
                }
                block = i >> DpqlAheadBlockBits;
                marks += i;
            }
            ++bytes_ahead;
            int b = input_bytes[i];
            if (b == closing) {
                end = i + 1;
                break;
            }
            i += b == DpqlByteBackslash ? 2 : 1;
        }
        map quoted_ends{closing}{$1} = end, marks;
        return end;
    }

    #! Returns the offset after a regular expression, or the given offset if there is none
    /** @param offset the byte offset after a regular expression operator; leading whitespace is skipped

        @return the offset after the closing \c "/", or \a offset if no complete regular expression starts there
    */
    private int skipRegex(int offset) {
        int i = skipWhitespaceBytes(offset);
        bytes_ahead += i - offset;
        if (input_bytes[i] != DpqlByteSlash) {
            return offset;
        }
        int end = skipQuoted(i + 1, DpqlByteSlash);
        return end > len ? offset : end;
    }

    #! Returns the first byte offset from the given one on that isn't whitespace
    private:internal int skipWhitespaceBytes(int offset) {
        int i = offset;
        while (i < len && isWhitespaceByte(input_bytes[i])) {
            ++i;
        }
        return i;
    }

    #! Returns True if the input at the given offset starts with a prefix expression operator applied to an argument
    /** Leading whitespace is skipped.  The identifier is scanned like @ref scanIdentifier() and matched
        case-insensitively against the prefix expression operators.  The operator name only introduces an operator
        when an argument follows, which can start with a \c "(" (<tt>(take (-1), \@x)</tt>); when it is followed by a
        list or hash delimiter (\c ",", \c "=", \c ")") or the end of input, it is a plain word in a list literal.

        @param offset the byte offset to start scanning from

        @return True if the input at \a offset starts with a prefix expression operator followed by an argument
    */
    private bool startsWithPrefixOperator(int offset) {
        int start = skipWhitespaceBytes(offset);
        int i = start;
        while (True) {
            i = skipClass(i, DpqlClassWord);
            if (input_bytes[i] != DpqlByteMinus || skipClass(i + 1, DpqlClassLetter) == i + 1) {
                break;
            }
            ++i;
        }
        if (i == start || !DpqlPrefixOperatorSpecs{getText(start, i).lwr()}) {
            return False;
        }
        i = skipWhitespaceBytes(i);
        if (i >= len) {
            return False;
        }
        int next = input_bytes[i];
        return next != DpqlByteComma && next != DpqlByteEquals && next != DpqlByteParenClose;
    }

    #! Returns True if the byte is an ASCII letter, a digit or \c _
    private:internal static bool isWordByte(int b) {
        return b < 0x80 && (DpqlByteClasses[b] & DpqlClassWord);
    }

    #! Returns True if the byte is a whitespace character
    private static bool isWhitespaceByte(int b) {
        return b == DpqlByteSpace || b == DpqlByteTab || b == DpqlByteReturn || b == DpqlByteNewline;
    }

    #! Scans a list literal (parse_to_qore_value format)
    private:internal hash<DpqlTokenInfo> scanListLiteral() {
        int start_line = line;
        int start_column = column;
        *int close = findClosingByte(pos, DpqlByteParenClose, False);
        if (exists close) {
            return makeToken(DPQL_TOK_LIST, take(close + 1), start_line, start_column);
        }
        string value = take(len);
        addError("This list has no closing ')': add one after its last value, such as (1, 2).", "DPQL-E013",
            start_line, start_column, line, column);
        return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
    }

    #! Scans a hash literal (parse_to_qore_value format)
    private:internal hash<DpqlTokenInfo> scanHashLiteral() {
        int start_line = line;
        int start_column = column;
        *int close = findClosingByte(pos, DpqlByteBraceClose, False);
        if (exists close) {
            return makeToken(DPQL_TOK_HASH, take(close + 1), start_line, start_column);
        }
        string value = take(len);
        addError("These key-value pairs have no closing '}': add one after the last pair, such as {a=1, b=2}.",
            "DPQL-E013",
            start_line, start_column, line, column);
        return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
    }

    #! Returns True if the next token is a date literal
    private bool looksLikeDateLiteral() {
        # YYYY-MM-DD
        return input_bytes[pos + 4] == DpqlByteMinus && input_bytes[pos + 7] == DpqlByteMinus
            && skipClass(pos, DpqlClassDigit) == pos + 4
            && skipClass(pos + 5, DpqlClassDigit) == pos + 7
            && skipClass(pos + 8, DpqlClassDigit) >= pos + 10;
    }

    #! Scans a date literal in ISO-8601 format
    private:internal hash<DpqlTokenInfo> scanDateLiteral() {
        int start_line = line;
        int start_column = column;
        string value = "";

        if (!readDigits(4, \value) || !expectByte(DpqlByteMinus, \value) || !readDigits(2, \value)
            || !expectByte(DpqlByteMinus, \value) || !readDigits(2, \value)) {
            addError("This date isn't complete: write it as 2026-10-23.", "DPQL-E011", start_line, start_column, line,
                column);
            return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
        }

        *int c = input_bytes[pos];
        if (c == DpqlByteUpperT || c == DpqlByteLowerT
            || (c == DpqlByteSpace && skipClass(pos + 1, DpqlClassDigit) > pos + 1)) {
            value += getText(pos, pos + 1);
            advanceAscii(pos + 1);
            if (!readDigits(2, \value) || !expectByte(DpqlByteColon, \value) || !readDigits(2, \value)) {
                addError("This date's time isn't complete: write hours and minutes after the T, such as "
                    "2026-10-23T14:30.", "DPQL-E011", start_line, start_column, line, column);
                return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
            }
            if (expectByte(DpqlByteColon, \value)) {
                if (!readDigits(2, \value)) {
                    addError("This date's seconds aren't complete: write two digits after the ':', such as "
                        "2026-10-23T14:30:05.", "DPQL-E011", start_line, start_column, line, column);
                    return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
                }
            }
            if (expectByte(DpqlByteDot, \value)) {
                if (!readDigits(1, \value, True)) {
                    addError("This date's fraction of a second isn't complete: write digits after the '.', such as "
                        "2026-10-23T14:30:05.250.", "DPQL-E011", start_line, start_column, line, column);
                    return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
                }
            }
            if (expectByte(DpqlByteUpperZ, \value) || expectByte(DpqlByteLowerZ, \value)) {
                # the time is in UTC
            } else if (expectByte(DpqlBytePlus, \value) || expectByte(DpqlByteMinus, \value)) {
                if (!readDigits(2, \value) || !expectByte(DpqlByteColon, \value) || !readDigits(2, \value)) {
                    addError("This date's time zone isn't complete: write hours and minutes after the + or -, such as "
                        "2026-10-23T14:30:00+02:00, or Z for UTC.", "DPQL-E011", start_line, start_column, line,
                        column);
                    return makeToken(DPQL_TOK_ERROR, value, start_line, start_column);
                }
            }
        }

        return makeToken(DPQL_TOK_DATE, value, start_line, start_column);
    }

    #! Returns True if the next token is a binary literal
    private bool looksLikeBinaryLiteral() {
        int end = skipClass(pos + 1, DpqlClassHex);
        return end > pos + 1 && input_bytes[end] == DpqlByteGreater;
    }

    #! Scans a binary literal (<tt>&lt;hex&gt;</tt>); looksLikeBinaryLiteral() is True
    private:internal hash<DpqlTokenInfo> scanBinaryLiteral() {
        int digits = skipClass(pos + 1, DpqlClassHex) - pos - 1;
        hash<DpqlTokenInfo> tok = takeToken(DPQL_TOK_BINARY, getText(pos, pos + digits + 2));
        if (digits % 2) {
            tok.type = DPQL_TOK_ERROR;
            addError("Binary data needs two hexadecimal digits for each byte, such as <0a1b>.", "DPQL-E012",
                tok.line, tok.column, line, column);
        } else {
            binary_end = pos;
        }
        return tok;
    }

    private bool readDigits(int count, reference<string> out, *bool allow_more) {
        int end = skipClass(pos, DpqlClassDigit);
        bool ok = end >= pos + count;
        if (ok && !allow_more) {
            end = pos + count;
        }
        out += getText(pos, end);
        advanceAscii(end);
        return ok;
    }

    private bool expectByte(int expected, reference<string> out) {
        if (input_bytes[pos] != expected) {
            return False;
        }
        out += chr(expected);
        advanceAscii(pos + 1);
        return True;
    }
}

} # namespace DataProvider
