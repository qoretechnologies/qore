# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDataProviderRecordIterator class definition

/* AbstractDataProviderRecordIterator.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
/** @defgroup dataprovider_logic_ops DataProvider Generic Logic Operators
    These are the generic logic operators that can be used using generic data provider APIs; all logical operations
    support logic short-circuiting
*/
#/@{
#! AND logic
public const string DP_OP_AND = "&&";

#! OR logic
public const string DP_OP_OR = "||";
#/@}

/** @defgroup dataprovider_generic_search_ops DataProvider Generic Search Operators
    These are the generic operators that can be used for searching using the generic data provider search APIs
*/
#/@{
#! Identifies the regex operator for use in generic search criteria
/** @see dp_op_like()
*/
public const string DP_SEARCH_OP_REGEX = "regex";

#! Identifies the generic data provider less than (<) operator for use in generic search criteria
/** @see dp_op_lt()
*/
public const string DP_SEARCH_OP_LT = "<";

#! Identifies the generic data provider less than or equals (<=) operator for use in generic search criteria
/** @see dp_op_le()
*/
public const string DP_SEARCH_OP_LE = "<=";

#! Identifies the generic data provider greater than operator (>) for use in generic search criteria
/** @see dp_op_gt()
*/
public const string DP_SEARCH_OP_GT = ">";

#! Identifies the generic data provider greater than or equals operator (>=) for use in generic search criteria
/** @see dp_op_ge()
*/
public const string DP_SEARCH_OP_GE = ">=";

#! Identifies the generic data provider not equals operator (!= or <>) for use in generic search criteria
/** @see dp_op_ne()
*/
public const string DP_SEARCH_OP_NE = "!=";

#! Identifies the generic data provider equals operator (=) for use in generic search criteria
/** @see dp_op_eq()
*/
public const string DP_SEARCH_OP_EQ = "==";

#! Identifies the generic data provider \c "between" operator for use in generic search criteria
/** @see dp_op_between()
*/
public const string DP_SEARCH_OP_BETWEEN = "between";

#! Identifies the generic data provider \c "in" operator for use in generic search criteria
/** @see dp_op_in()
*/
public const string DP_SEARCH_OP_IN = "in";

#! Identifies the generic data provider \c "not" operator for use in generic search criteria
/** @see dp_op_not()
*/
public const string DP_SEARCH_OP_NOT = "!";
#/@}

/** @defgroup dataprovider_extended_ops DataProvider Extended Operators
    These are extended operators for data manipulation, comparison, and conversion in DPQL expressions

    @since DataProvider 3.3
*/
#/@{
#! Absolute equality operator (===): returns True if both type and value are equal
public const string DP_OP_ABSOLUTE_EQ = "===";

#! Absolute not-equal operator (!==): returns True if type or value differ
public const string DP_OP_ABSOLUTE_NE = "!==";

#! Addition operator (+): adds values (numbers, strings, dates, lists)
public const string DP_OP_PLUS = "+";

#! Subtraction operator (-): subtracts the second value from the first
public const string DP_OP_MINUS = "-";

#! Multiplication operator (*): multiplies numeric values
public const string DP_OP_MULT = "*";

#! Division operator (/): divides the first numeric value by the second
public const string DP_OP_DIV = "/";

#! String starts-with operator
public const string DP_OP_STARTS_WITH = "starts-with";

#! String ends-with operator
public const string DP_OP_ENDS_WITH = "ends-with";

#! String contains operator
public const string DP_OP_CONTAINS = "contains";

#! List contains element operator
public const string DP_OP_LIST_CONTAINS = "listContains";

#! String contains any of a list of substrings
public const string DP_OP_CONTAINS_ANY = "contains-any";

#! List contains any of a list of values
public const string DP_OP_LIST_CONTAINS_ANY = "listContainsAny";

#! Find value in hash/list by dot-notation path
public const string DP_OP_FIND_IN = "findIn";

#! Has a "true" value (non-null, non-empty)
public const string DP_OP_HAS_VALUE = "has-value";

#! In range: >= lower bound and < upper bound
public const string DP_OP_RANGE = "inRange";

#! Regex match operator (=~)
public const string DP_OP_REGEX_MATCH = "regex-match";

#! Regex non-match operator (!~)
public const string DP_OP_REGEX_NMATCH = "regex-nmatch";

#! Regex substitution operator
public const string DP_OP_REGEX_SUBST = "regex-subst";

#! Simple string replacement
public const string DP_OP_REPLACE = "replace";

#! Get byte size (or element count for hashes/lists)
public const string DP_OP_SIZE = "size";

#! Get character length (or element count for hashes/lists)
public const string DP_OP_LENGTH = "length";

#! Get display character width of a string
public const string DP_OP_CHAR_WIDTH = "width";

#! Get character encoding name of a string
public const string DP_OP_CHAR_ENCODING = "encoding";

#! Remove accents from a string
public const string DP_OP_UNACCENT = "unaccent";

#! Convert string to lower case
public const string DP_OP_TO_LOWER = "lwr";

#! Convert string to upper case
public const string DP_OP_TO_UPPER = "upr";

#! Join list elements with a separator string
public const string DP_OP_JOIN = "join";

#! Function-call name for the list join operator
public const string DP_FUNC_JOIN = DP_OP_JOIN;

#! Convert string/binary to hex string
public const string DP_OP_TO_HEX = "to-hex";

#! Convert string/binary to base64 string
public const string DP_OP_TO_BASE64 = "to-base64";

#! Convert string/binary to base64-URL string (RFC 4648)
public const string DP_OP_TO_BASE64_URL = "to-base64-url";

#! Convert value to string
public const string DP_OP_TO_STRING = "toString";

#! Convert value to integer
public const string DP_OP_TO_INT = "toInt";

#! Convert value to boolean
public const string DP_OP_TO_BOOL = "toBool";

#! Convert value to float
public const string DP_OP_TO_FLOAT = "toFloat";

#! Convert value to arbitrary-precision number
public const string DP_OP_TO_NUMBER = "toNumber";

#! Convert value to date
public const string DP_OP_TO_DATE = "toDate";

#! Ternary conditional operator (condition ? true_val : false_val)
public const string DP_OP_TERNARY = "ternary";
#/@}

/** @defgroup dpql_function_ops DPQL Function Operator Constants
    These constants define function operators for accessing data elements in DPQL expressions
*/
#/@{
#! Index function: access a single element by index (e.g., \c index(\@items, 0))
public const string DP_FUNC_INDEX = "index";

#! Slice function: access multiple elements by indices/ranges (e.g., \c slice(\@items, 0..3))
public const string DP_FUNC_SLICE = "slice";

#! Key function: access hash values by key (e.g., \c key(\@record, "name"))
public const string DP_FUNC_KEY = "key";

#! List wildcard accessor: the accessors after <tt>[*]</tt> evaluated for each item of a list (e.g., <tt>\@orders[*].id</tt>)
/** Written <tt>source[*]</tt> in DPQL; its arguments are the source and the expression evaluated for each item, which
    is evaluated as the body of @ref DP_OP_MAP "map" is: <tt>\@orders[*].id</tt> is <tt>map \@id, \@orders</tt>.
    When the accessors after <tt>[*]</tt> do not start with a field, they are applied to the item itself, which is given by
    @ref DP_FUNC_WILDCARD_ITEM

    @see @ref dpql_wildcards

    @since DataProvider 3.10
*/
public const string DP_FUNC_LIST_WILDCARD = "list_wildcard";

#! Hash wildcard accessor: the accessors after \c {*} evaluated for each value of a hash (e.g., <tt>\@prices{*}</tt>)
/** Written <tt>source{*}</tt> in DPQL; its arguments are the source and the expression evaluated for each value, which
    is evaluated as the body of @ref DP_OP_MAP "map" is: <tt>\@prices{*}.amount</tt> is
    <tt>map \@value.amount, \@prices</tt>

    @see @ref dpql_wildcards

    @since DataProvider 3.10
*/
public const string DP_FUNC_HASH_WILDCARD = "hash_wildcard";

#! The item of the innermost enclosing list wildcard (@ref DP_FUNC_LIST_WILDCARD)
/** Used for the accessors after <tt>[*]</tt> that do not start with a field, such as <tt>[0]</tt> in <tt>\@matrix[*][0]</tt>, and
    for a trailing <tt>[*]</tt>; it has no meaning outside of a list wildcard and is not written in DPQL

    @see @ref dpql_wildcards

    @since DataProvider 3.10
*/
public const string DP_FUNC_WILDCARD_ITEM = "wildcard_item";
#/@}

/** @defgroup dpql_extended_function_ops DPQL Extended Function Operator Constants
    These constants define extended function operators for DPQL expressions

    @since DataProvider 3.3
*/
#/@{
#! Substring extraction function
public const string DP_FUNC_SUBSTR = "substr";

#! Format date as string
public const string DP_FUNC_FORMAT_DATE = "format_date";

#! Format number as string
public const string DP_FUNC_FORMAT_NUMBER = "format_number";

#! Split string by regular expression
public const string DP_FUNC_SPLIT_REGEX = "split_regex";

#! Split string by separator, optionally respecting quotes
public const string DP_FUNC_SPLIT_QUOTED = "split_quoted";

#! Parse hex string to binary
public const string DP_FUNC_PARSE_HEX = "parse_hex";

#! Parse base64 string to binary
public const string DP_FUNC_PARSE_BASE64 = "parse_base64";

#! Parse base64-URL string (RFC 4648) to binary
public const string DP_FUNC_PARSE_BASE64_URL = "parse_base64_url";

#! Parse base64 string to string with optional encoding
public const string DP_FUNC_PARSE_BASE64_TO_STRING = "parse_base64_to_string";

#! Parse base64-URL string (RFC 4648) to string with optional encoding
public const string DP_FUNC_PARSE_BASE64_URL_TO_STRING = "parse_base64_url_to_string";

#! Compute cryptographic digest (returns hex string)
public const string DP_FUNC_DIGEST = "digest";

#! Compute HMAC (returns hex string)
public const string DP_FUNC_HMAC = "hmac";

#! Encrypt data
public const string DP_FUNC_ENCRYPT = "encrypt";

#! Decrypt data
public const string DP_FUNC_DECRYPT = "decrypt";

#! URL-encode a string
public const string DP_FUNC_ENCODE_URL = "encode_url";

#! URL-decode a string
public const string DP_FUNC_DECODE_URL = "decode_url";

#! Returns the current date/time, which can be the transaction start on a database
public const string DP_FUNC_NOW = "now";

#! Reads the clock no earlier than the start of the statement
/** In memory this calls \c now_us() on each evaluation. When pushed down, it reads the database clock at
    statement start or during execution, at the server's resolution. To sample after a wait, send a separate
    statement. Two readings can share a tick and clock adjustments can move time backwards.
*/
public const string DP_FUNC_STATEMENT_TIME = "statement_time";

#! Split string by plain separator
public const string DP_FUNC_SPLIT = "split";

#! Concatenate multiple values as strings
public const string DP_FUNC_CONCAT = "concat";

#! Trim whitespace (or custom characters) from both sides of a string
public const string DP_FUNC_TRIM = "trim";

#! Trim whitespace (or custom characters) from the left side of a string
public const string DP_FUNC_LTRIM = "ltrim";

#! Trim whitespace (or custom characters) from the right side of a string
public const string DP_FUNC_RTRIM = "rtrim";

#! Returns the absolute value of a number
public const string DP_FUNC_ABS = "abs";

#! Rounds a number to the given number of decimal places
public const string DP_FUNC_ROUND = "round";

#! Returns the largest integer not greater than the argument
public const string DP_FUNC_FLOOR = "floor";

#! Returns the smallest integer not less than the argument
public const string DP_FUNC_CEIL = "ceil";

#! Returns the sum of numeric list elements
public const string DP_FUNC_SUM = "sum";

#! Returns the arithmetic mean of numeric list elements
public const string DP_FUNC_AVG = "avg";

#! Returns the smallest numeric, date, or string list element
public const string DP_FUNC_MIN = "min";

#! Returns the largest numeric, date, or string list element
public const string DP_FUNC_MAX = "max";

#! Counts list elements satisfying an item-scoped predicate
public const string DP_FUNC_COUNT_IF = "count_if";

#! Returns the first occurrence of each distinct projected value
public const string DP_FUNC_DISTINCT = "distinct";

#! Stably sorts values or records by an optional field path
public const string DP_FUNC_SORT = "sort";

#! Stably sorts a list of records by one or more literal keys
public const string DP_FUNC_SORT_BY = "sort_by";

#! Groups the original list elements by a field path
public const string DP_FUNC_GROUP_BY = "group_by";

#! Returns the greatest of the supplied values
public const string DP_FUNC_GREATEST = "greatest";

#! Returns the least of the supplied values
public const string DP_FUNC_LEAST = "least";

#! Returns the median of the numeric values in a list
public const string DP_FUNC_MEDIAN = "median";

#! Expands nested lists one level in source order
public const string DP_FUNC_FLATTEN = "flatten";

#! Returns the first element with the smallest key at a field path
public const string DP_FUNC_MIN_BY = "min_by";

#! Returns the first element with the largest key at a field path
public const string DP_FUNC_MAX_BY = "max_by";

#! Returns a linearly interpolated percentile on a scale from 0 to 100
public const string DP_FUNC_PERCENTILE = "percentile";

#! Returns the first non-NOTHING argument
public const string DP_FUNC_COALESCE = "coalesce";

#! Returns NOTHING if the two arguments are equal, otherwise returns the first argument
public const string DP_FUNC_NULLIF = "nullif";

#! Returns a relative date/time value representing the given number of years
public const string DP_FUNC_YEARS = "years";

#! Returns a relative date/time value representing the given number of months
public const string DP_FUNC_MONTHS = "months";

#! Returns a relative date/time value representing the given number of weeks
public const string DP_FUNC_WEEKS = "weeks";

#! Returns a relative date/time value representing the given number of days
public const string DP_FUNC_DAYS = "days";

#! Returns a relative date/time value representing the given number of hours
public const string DP_FUNC_HOURS = "hours";

#! Returns a relative date/time value representing the given number of minutes
public const string DP_FUNC_MINUTES = "minutes";

#! Returns a relative date/time value representing the given number of seconds
public const string DP_FUNC_SECONDS = "seconds";

#! Returns a relative date/time value representing the given number of milliseconds
public const string DP_FUNC_MILLISECONDS = "milliseconds";

#! Returns a relative date/time value representing the given number of microseconds
public const string DP_FUNC_MICROSECONDS = "microseconds";

#! Extracts the year component from a date/time value
public const string DP_FUNC_GET_YEAR = "get_year";

#! Extracts the month component from a date/time value
public const string DP_FUNC_GET_MONTH = "get_month";

#! Extracts the day component from a date/time value
public const string DP_FUNC_GET_DAY = "get_day";

#! Extracts the hour component from a date/time value
public const string DP_FUNC_GET_HOUR = "get_hour";

#! Extracts the minute component from a date/time value
public const string DP_FUNC_GET_MINUTE = "get_minute";

#! Extracts the second component from a date/time value
public const string DP_FUNC_GET_SECOND = "get_second";

#! Maps a list by applying an expression to each element, returning a new list
public const string DP_OP_MAP = "map";

#! Maps a list or hash by applying key and value expressions to each element, returning a hash
public const string DP_OP_HASH_MAP = "hash_map";

#! Filters a list or hash source by applying a predicate expression to each element
public const string DP_OP_SELECT = "select";

#! Returns the first element in a list or hash source, optionally matching a predicate
public const string DP_OP_FIRST = "first";

#! Returns True if any source element or predicate result is true
public const string DP_OP_ANY = "any";

#! Returns True if all predicate results are true
public const string DP_OP_ALL = "all";

#! Counts source elements, optionally matching a predicate
public const string DP_OP_COUNT = "count";

#! Returns the first N elements from a list or hash source
public const string DP_OP_TAKE = "take";

#! Drops the first N elements from a list or hash source
public const string DP_OP_DROP = "drop";

#! Returns source elements until a predicate becomes false
public const string DP_OP_TAKEWHILE = "takewhile";

#! Returns source elements until a predicate becomes true
public const string DP_OP_TAKEUNTIL = "takeuntil";
#/@}

/** @defgroup dpql_extended_operator_ops2 DPQL Extended Operator Constants (Part 2)
    These constants define extended operators for DPQL expressions

    @since DataProvider 3.3
*/
#/@{
#! Returns True if the argument is NOTHING (null)
public const string DP_OP_IS_NULL = "isNull";

#! Returns True if the argument is not NOTHING (not null)
public const string DP_OP_IS_NOT_NULL = "isNotNull";

#! Returns True if the record has the field that a field reference names, also when the field has no value
/** Written in DPQL as <tt>exists \@field</tt>; see @ref dpql_exists

    @since DataProvider 3.11
*/
public const string DP_OP_EXISTS = "exists";

#! Returns True if the first argument is not found in the second argument (list)
public const string DP_OP_NOT_IN = "notIn";

#! Modulus operator: returns the remainder of dividing the first argument by the second
public const string DP_OP_MOD = "mod";

#! SQL LIKE operator: pattern matching with % and _ wildcards
public const string DP_OP_LIKE = "like";

#! Serialize value to YAML string
public const string DP_FUNC_MAKE_YAML = "make_yaml";

#! Deserialize YAML string to data
public const string DP_FUNC_PARSE_YAML = "parse_yaml";

#! Serialize value to JSON string
public const string DP_FUNC_MAKE_JSON = "make_json";

#! Deserialize JSON string to data
public const string DP_FUNC_PARSE_JSON = "parse_json";

#! Serialize value to XML string
public const string DP_FUNC_MAKE_XML = "make_xml";

#! Deserialize XML string to data
public const string DP_FUNC_PARSE_XML = "parse_xml";
#/@}

/** @defgroup dpql_strict_conversion_ops DPQL Strict Parsing and Checking Function Constants
    These constants define functions that parse and check values strictly: invalid input raises an error, and is
    never given as a value that can be mistaken for a valid result

    @since DataProvider 3.17
*/
#/@{
#! Parses text as an integer strictly: invalid text raises an error and never gives \c 0
public const string DP_FUNC_PARSE_INT = "parse_int";

#! Parses text as a number strictly with a scale (the number of decimal places allowed); invalid text raises an error
public const string DP_FUNC_PARSE_NUMBER = "parse_number";

#! Parses text as a date with the first of a list of date masks that matches the whole text exactly
public const string DP_FUNC_PARSE_DATE = "parse_date";

#! Returns True if the value is absent or a string of only whitespace
public const string DP_FUNC_IS_BLANK = "is_blank";

#! Returns True if a value has the type named by a type name written in the expression
/** @since DataProvider 3.18
*/
public const string DP_FUNC_IS_TYPE = "is_type";

#! Returns a duration (a relative date) as an integer number of milliseconds
/** @since DataProvider 3.18
*/
public const string DP_FUNC_DURATION_MS = "duration_ms";

#! Parses text as a boolean strictly: only \c true, \c false, \c 1 and \c 0 are accepted
/** @since DataProvider 3.18
*/
public const string DP_FUNC_PARSE_BOOL = "parse_bool";

#! Formats values with a format string written in the expression, with the rules of @ref Qore::sprintf() "sprintf()"
/** @since DataProvider 3.18
*/
public const string DP_FUNC_FORMAT = "format";
#/@}

/** @defgroup dpql_expression_types DPQL Expression Type Constants
    These constants define special expression types for DPQL
*/
#/@{
#! Value expression type: evaluates and returns a field reference value
/** This expression type wraps a bare field reference and returns its evaluated value.
    It allows field references to be used as standalone expressions without requiring
    a comparison operator.

    @par Example:
    @code
    # "@name" parses to:
    {
        "exp": "value",
        "args": (<DataProviderFieldReference>{"field": "name"},),
    }
    @endcode

    @since DataProvider 3.3
*/
public const string DP_EXPR_VALUE = "value";

#! Template expression operator
/** Used to wrap a standalone template reference as an expression.

    @par Example
    @code{.py}
    # "$static:name" parses to:
    {
        "exp": "template",
        "args": (<DataProviderTemplateReference>{"tmpl_context": "static", "tmpl_value": "name", "raw": "$static:name"},),
    }
    @endcode

    @since DataProvider 3.3
*/
public const string DP_EXPR_TEMPLATE = "template";
#/@}

#! Operator alias map; maps from old operator names to canonical ones
public const hash<auto> OperatorAliasMap = {
    "AND": DP_OP_AND,
    "OR": DP_OP_OR,
    "NOT": DP_SEARCH_OP_NOT,
    "not": DP_SEARCH_OP_NOT,
    "=": DP_SEARCH_OP_EQ,
    "eq": DP_SEARCH_OP_EQ,
    "ne": DP_SEARCH_OP_NE,
    "lt": DP_SEARCH_OP_LT,
    "le": DP_SEARCH_OP_LE,
    "gt": DP_SEARCH_OP_GT,
    "ge": DP_SEARCH_OP_GE,
    "BETWEEN": DP_SEARCH_OP_BETWEEN,
    "IN": DP_SEARCH_OP_IN,
    # Extended operator aliases (since DataProvider 3.3)
    "EQUALS": DP_SEARCH_OP_EQ,
    "ABSOLUTE-EQUALS": DP_OP_ABSOLUTE_EQ,
    "NOT-EQUALS": DP_SEARCH_OP_NE,
    "ABSOLUTE-NOT-EQUALS": DP_OP_ABSOLUTE_NE,
    "LESS-THAN": DP_SEARCH_OP_LT,
    "LESS-THAN-OR-EQUALS": DP_SEARCH_OP_LE,
    "GREATER-THAN": DP_SEARCH_OP_GT,
    "GREATER-THAN-OR-EQUALS": DP_SEARCH_OP_GE,
    "PLUS": DP_OP_PLUS,
    "MINUS": DP_OP_MINUS,
    "MULTIPLY": DP_OP_MULT,
    "DIVIDE": DP_OP_DIV,
    "FORMAT-DATE": DP_FUNC_FORMAT_DATE,
    "FORMAT-NUMBER": DP_FUNC_FORMAT_NUMBER,
    "STARTS-WITH": DP_OP_STARTS_WITH,
    "ENDS-WITH": DP_OP_ENDS_WITH,
    "CONTAINS": DP_OP_CONTAINS,
    "LIST-CONTAINS": DP_OP_LIST_CONTAINS,
    "CONTAINS-ANY": DP_OP_CONTAINS_ANY,
    "LIST-CONTAINS-ANY": DP_OP_LIST_CONTAINS_ANY,
    "FIND-IN": DP_OP_FIND_IN,
    "HAS-VALUE": DP_OP_HAS_VALUE,
    "REGEX-MATCH": DP_OP_REGEX_MATCH,
    "REGEX-NMATCH": DP_OP_REGEX_NMATCH,
    "REGEX-SUBST": DP_OP_REGEX_SUBST,
    # Bridge legacy search-op name to the canonical expression-op name so that
    # expression maps keyed on DP_OP_REGEX_MATCH resolve a `regex` lookup.
    DP_SEARCH_OP_REGEX: DP_OP_REGEX_MATCH,
    "REPLACE": DP_OP_REPLACE,
    "SUBSTR": DP_FUNC_SUBSTR,
    "IN-RANGE": DP_OP_RANGE,
    "SIZE": DP_OP_SIZE,
    "LENGTH": DP_OP_LENGTH,
    "WIDTH": DP_OP_CHAR_WIDTH,
    "ENCODING": DP_OP_CHAR_ENCODING,
    "UNACCENT": DP_OP_UNACCENT,
    "TO-LOWER": DP_OP_TO_LOWER,
    "TO-UPPER": DP_OP_TO_UPPER,
    "SPLIT-REGEX": DP_FUNC_SPLIT_REGEX,
    "SPLIT-QUOTED": DP_FUNC_SPLIT_QUOTED,
    "JOIN": DP_OP_JOIN,
    "TO-HEX": DP_OP_TO_HEX,
    "TO-BASE64": DP_OP_TO_BASE64,
    "TO-BASE64-URL": DP_OP_TO_BASE64_URL,
    "PARSE-HEX": DP_FUNC_PARSE_HEX,
    "PARSE-BASE64": DP_FUNC_PARSE_BASE64,
    "PARSE-BASE64-URL": DP_FUNC_PARSE_BASE64_URL,
    "PARSE-BASE64-TO-STRING": DP_FUNC_PARSE_BASE64_TO_STRING,
    "PARSE-BASE64-URL-TO-STRING": DP_FUNC_PARSE_BASE64_URL_TO_STRING,
    "DIGEST": DP_FUNC_DIGEST,
    "HMAC": DP_FUNC_HMAC,
    "ENCRYPT": DP_FUNC_ENCRYPT,
    "DECRYPT": DP_FUNC_DECRYPT,
    "TO-STRING": DP_OP_TO_STRING,
    "TO-INT": DP_OP_TO_INT,
    "TO-BOOL": DP_OP_TO_BOOL,
    "TO-FLOAT": DP_OP_TO_FLOAT,
    "TO-NUMBER": DP_OP_TO_NUMBER,
    "TO-DATE": DP_OP_TO_DATE,
    "MAKE-YAML": DP_FUNC_MAKE_YAML,
    "PARSE-YAML": DP_FUNC_PARSE_YAML,
    "MAKE-JSON": DP_FUNC_MAKE_JSON,
    "PARSE-JSON": DP_FUNC_PARSE_JSON,
    "MAKE-XML": DP_FUNC_MAKE_XML,
    "PARSE-XML": DP_FUNC_PARSE_XML,
    "ENCODE-URL": DP_FUNC_ENCODE_URL,
    "DECODE-URL": DP_FUNC_DECODE_URL,
    "TERNARY": DP_OP_TERNARY,
};

#! Generic operator info hash as returned by generic dp_op_* helper functions
public hashdecl SearchOperatorInfo {
    string op;   #!< the operator string code
    auto arg;    #!< optional argument
    int op_args = 1;
}

#! Optimizes anchored \c ^...$ patterns containing multiple \c .* wildcards and only literal segments between them
#! (such as patterns generated by @ref dp_op_like()) into atomic lazy groups so in-memory PCRE evaluation runs in
#! linear time without catastrophic backtracking, while keeping the original pattern portable for SQL databases.
/** Returns the pattern unchanged if it has another form or if the options have no @ref Qore::RE_DotAll "RE_DotAll"

    @since %DataProvider 3.50
*/
public string sub dp_optimize_like_regex(string pattern, *int opts) {
    if (!opts || !(opts & RE_DotAll) || (opts & (RE_Extended | RE_Ungreedy)) || pattern.length() < 6
            || pattern[0] != "^" || pattern[pattern.length() - 1] != "$") {
        return pattern;
    }
    string inner = pattern.substr(1, pattern.length() - 2);
    list<string> parts = ();
    string cur = "";
    int len = inner.length();
    int i = 0;
    while (i < len) {
        string ch = inner[i];
        if (ch == "\\") {
            # an escaped letter or digit is not a literal (\\Q, \\c, \\d): leave user regex untouched
            if (i + 1 >= len || inner[i + 1] =~ /[[:alnum:]]/) {
                return pattern;
            }
            cur += "\\" + inner[i + 1];
            i += 2;
            continue;
        }
        if (ch == "." && i + 1 < len && inner[i + 1] == "*") {
            push parts, cur;
            cur = "";
            i += 2;
            continue;
        }
        # any other unescaped regex metacharacter: leave user regex untouched
        if (ch =~ /[.+*?\[\]^$(){}|]/) {
            return pattern;
        }
        cur += ch;
        ++i;
    }
    push parts, cur;
    # only rewrite when there are at least 2 .* wildcards (3+ segments)
    if (parts.size() < 3) {
        return pattern;
    }
    string rv = "^" + parts[0];
    int last = parts.size() - 1;
    for (int j = 1; j < last; ++j) {
        if (parts[j].val()) {
            rv += "(?>.*?" + parts[j] + ")";
        }
    }
    if (parts[last].val()) {
        rv += ".*" + parts[last] + "$";
    } else {
        rv += ".*$";
    }
    return rv;
}

#! Bitmask of all valid %Qore regular expression option constants for regex() matching (excludes RE_Global = 1 << 32)
public const ValidRegexOptMask = RE_Caseless | RE_DotAll | RE_Extended | RE_MultiLine
    | RE_Unicode | RE_Ungreedy | RE_DollarEndOnly | RE_Anchored | RE_DupNames;

#! a hash of valid operators for use in generic search criteria
/** Values of the same type are compared here, without the call that converts the others
*/
public const hash<auto> DefaultGenericSearchOpMap = {
    DP_SEARCH_OP_REGEX: (
        "code": bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            string pattern;
            int opts = 0;
            if (cmd.arg.typeCode() == NT_LIST) {
                if (cmd.arg.size() > 2) {
                    throw "REGEX-OPTION-ERROR", sprintf("regex operator expects at most 2 arguments (pattern and "
                        "options); got %d arguments: %y", cmd.arg.size(), cmd.arg);
                }
                if (!exists cmd.arg[0] || cmd.arg[0].typeCode() != NT_STRING) {
                    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("field %y: regex operator requires a string "
                        "pattern; got type %y", field_name, cmd.arg[0].type());
                }
                pattern = cmd.arg[0];
                auto raw_opts = cmd.arg[1];
                if (exists raw_opts) {
                    if (raw_opts.typeCode() == NT_INT) {
                        if (raw_opts < 0 || (raw_opts & ~ValidRegexOptMask)) {
                            throw "REGEX-OPTION-ERROR", sprintf("invalid option bits %y; expected a combination of "
                                "RE_* flags", raw_opts);
                        }
                        opts = raw_opts;
                    } else if (raw_opts.typeCode() == NT_LIST) {
                        foreach auto opt in (raw_opts) {
                            if (opt.typeCode() != NT_STRING || !RegexOpts.hasKey(opt)
                                    || (RegexOpts{opt} & ~ValidRegexOptMask)) {
                                throw "REGEX-OPTION-ERROR", sprintf("invalid regex option %y; expected a key of "
                                    "RegexOpts (%y)", opt, keys RegexOpts);
                            }
                            opts |= RegexOpts{opt};
                        }
                    } else {
                        throw "REGEX-OPTION-ERROR", sprintf("invalid regex options argument %y (type %y); expected "
                            "an int bitmask, a list of RegexOpts keys, or NOTHING", raw_opts, raw_opts.type());
                    }
                }
            } else {
                if (!exists cmd.arg || cmd.arg.typeCode() != NT_STRING) {
                    throw "DATA-PROVIDER-EXPRESSION-ERROR", sprintf("field %y: regex operator requires a string "
                        "pattern; got type %y", field_name, cmd.arg.type());
                }
                pattern = cmd.arg;
            }
            string text;
            switch (field_value.typeCode()) {
                case NT_FLOAT:
                    text = DataProvider::getFloatText(field_value);
                    break;
                case NT_NUMBER:
                    text = DataProvider::getExactNumberText(field_value);
                    break;
                default:
                    text = field_value.toString();
                    break;
            }
            return regex(text, dp_optimize_like_regex(pattern, opts), opts);
        },
        "op_args": 2,
    ),
    DP_SEARCH_OP_LT: (
        "code": bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            return field_value.typeCode() == cmd.arg.typeCode()
                ? field_value < cmd.arg
                : dp_lt(field_value, cmd.arg);
        },
    ),
    DP_SEARCH_OP_LE: (
        "code": bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            return field_value.typeCode() == cmd.arg.typeCode()
                ? field_value <= cmd.arg
                : dp_le(field_value, cmd.arg);
        },
    ),
    DP_SEARCH_OP_GT: (
        "code": bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            return field_value.typeCode() == cmd.arg.typeCode()
                ? field_value > cmd.arg
                : dp_gt(field_value, cmd.arg);
        },
    ),
    DP_SEARCH_OP_GE: (
        "code": bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            return field_value.typeCode() == cmd.arg.typeCode()
                ? field_value >= cmd.arg
                : dp_ge(field_value, cmd.arg);
        },
    ),
    DP_SEARCH_OP_NE: (
        "code": bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            return field_value.typeCode() == cmd.arg.typeCode()
                ? field_value != cmd.arg
                : !dp_eq(field_value, cmd.arg);
        },
    ),
    DP_SEARCH_OP_EQ: (
        "code": bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            return field_value.typeCode() == cmd.arg.typeCode()
                ? field_value == cmd.arg
                : dp_eq(field_value, cmd.arg);
        },
    ),
    DP_SEARCH_OP_BETWEEN: (
        "code": bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            return dp_ge(field_value, cmd.arg[0]) && dp_le(field_value, cmd.arg[1]);
        },
        "op_args": 2,
    ),
    DP_SEARCH_OP_IN: (
        # as in SQL, the result is unknown (no value) if it depends on a record or a list element without a value, and
        # "not" keeps it, so that neither the operator nor its negation finds the record
        "code": *bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            # no value is in an empty list; "not" finds every record
            if (!cmd.arg && (cmd.arg.typeCode() == NT_LIST || cmd.arg.typeCode() == NT_HASH)) {
                return False;
            }
            if (!exists cmd.arg || !exists field_value || field_value === NULL) {
                return;
            }
            if (cmd.arg.typeCode() == NT_HASH) {
                return cmd.arg{field_value} ?? False;
            }
            return dp_in3(field_value, cmd.arg);
        },
    ),
    DP_SEARCH_OP_NOT: (
        "recursive": True,
        "code": bool sub (hash<auto> cmd, auto field_value, string field_name, hash<auto> rec) {
            return !field_value;
        },
    ),
};

/** @defgroup dataprovider_generic_search_op_funcs DataProvider Generic Search Operator Functions
    These are the generic operators that can be used for searching using the generic data provider search APIs:
    - dp_op_between(): for the \c "between" operator
    - dp_op_in(): for the \c "in" operator
    - dp_op_like(): for the \c "like" operator
    - dp_op_ge(): for the \c ">=" operator when comparing field values to immediate values
    - dp_op_gt(): for the \c ">" operator when comparing field values to immediate values
    - dp_op_le(): for the \c "<=" operator when comparing field values to immediate values
    - dp_op_lt(): for the \c "<" operator when comparing field values to immediate values
    - dp_op_ne(): for the \c "!=" or \c "<>" operator when comparing field values to immediate values
    - dp_op_eq(): for the \c "=" operator when comparing field values to immediate values
    - dp_op_not(): for negating other operators
    - dp_op_regex(): for the regular expression matches

    With a data provider that has no search expressions, a float and an arbitrary-precision number are equal only if
    their values are exactly equal, while an expression compares the number with the first 15 significant digits of the
    float; see @ref dpql_number_float "Numbers and Floats".
*/
#/@{
#! returns an @ref SearchOperatorInfo hash
public hash<SearchOperatorInfo> sub dp_make_op(string op, auto arg, *int op_args) {
    int op_args_int = exists op_args ? op_args : (DefaultGenericSearchOpMap{op}.op_args ?? 1);
    return new hash<SearchOperatorInfo>({
        "op": op,
        "arg": arg,
        "op_args": op_args_int,
    });
}

#! returns an @ref SearchOperatorInfo hash for regular expression matches
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_regex("Smith$")});
    @endcode

    A regular expression follows the rules of the engine that evaluates it: %Qore if the data provider compares the
    records itself, otherwise the database or the service.  In PostgreSQL, for example, \c "$" does not match before a
    line end at the end of the text, and \c "." matches a line end; in MySQL, the collation of the column decides which
    letters are equal.

    @param str the argument for the operator

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_regex(string str) {
    return dp_make_op(DP_SEARCH_OP_REGEX, str);
}

#! returns an @ref SearchOperatorInfo hash for the SQL-like \c "like" operator with the given argument
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_like("%Smith%")});
    @endcode

    @param str the argument for the operator; \c "%" matches any sequence of characters, also line ends, and regex
    metacharacters are escaped so they match literally

    @note
    - The argument of the operator is the pattern \c ^...$ with the options \c "s" (@ref Qore::RE_DotAll "RE_DotAll")
      and @ref Qore::RE_DollarEndOnly "RE_DollarEndOnly", so that the whole text must match, as with \c LIKE in SQL:
      \c dp_op_like("abc") does not match \c "abc\n".  Expression-capable providers for PostgreSQL, Oracle, MySQL,
      MariaDB and SQLite3 translate it to the form of the database
    - In a pattern of @ref dp_op_regex(), \c $ also matches before a line end at the end of the text, and \c "."
      matches no line end without the option \c "s", except on PostgreSQL and on MySQL before 8.0.4

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_like(string str) {
    # escape regex metacharacters so only % is special; the options let % match line ends and $ only the end of the
    # text, while the pattern stays portable: SQL regex engines have different forms for both
    str =~ s/([\\.+*?\[\]^$(){}|])/\\$1/g;
    str =~ s/%/.*/g;
    return dp_make_op(DP_SEARCH_OP_REGEX, ("^" + str + "$", ("s", "RE_DollarEndOnly")));
}

#! returns an @ref SearchOperatorInfo hash for the \c "<" operator with the given argument
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_lt("Zebra")});
    @endcode

    @param arg the argument for the operator

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_lt(auto arg) {
    return dp_make_op(DP_SEARCH_OP_LT, arg);
}

#! returns an @ref SearchOperatorInfo hash for the \c "<=" operator with the given argument
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_le("Zebra")});
    @endcode

    @param arg the argument for the operator

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_le(auto arg) {
    return dp_make_op(DP_SEARCH_OP_LE, arg);
}

#! returns an @ref SearchOperatorInfo hash for the \c ">" operator with the given argument
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_gt("Apple")});
    @endcode

    @param arg the argument for the operator

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_gt(auto arg) {
    return dp_make_op(DP_SEARCH_OP_GT, arg);
}

#! returns an @ref SearchOperatorInfo hash for the \c ">=" operator with the given argument
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_ge("Apple")});
    @endcode

    @param arg the argument for the operator

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_ge(auto arg) {
    return dp_make_op(DP_SEARCH_OP_GE, arg);
}

#! returns an @ref SearchOperatorInfo hash for the \c "!=" or \c "<>" operator with the given argument
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_ne("Smith")});
    @endcode

    @param arg the argument for the operator

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_ne(auto arg) {
    return dp_make_op(DP_SEARCH_OP_NE, arg);
}

#! returns an @ref SearchOperatorInfo hash for the \c "=" operator with the given argument
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_eq("Smith")});
    @endcode

    @param arg the argument for the operator; a number and a string with a number are compared with all their
    digits, as a value without an operator is; only a comparison with a float in memory finds the float \c 0.1 with
    \c number(0.1), which has the digits \c 0.10000000000000001

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_eq(auto arg) {
    return dp_make_op(DP_SEARCH_OP_EQ, arg);
}

#! returns an @ref SearchOperatorInfo hash for the \c "between" operator with the given arguments
/** Neither of which can be @ref null or @ref nothing

    @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_between("US", "UX")});
    @endcode

    @param l the lower bound for the \c "between" operator
    @param r the upper bound for the \c "between" operator

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_between(auto l, auto r) {
    return dp_make_op(DP_SEARCH_OP_BETWEEN, (l, r));
}

#! returns an @ref SearchOperatorInfo hash for the \c "in" operator with all arguments passed to the function
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_in(200, 300, 500, 9)});
    @endcode

    @note For a record or a list element without a value, the result is that of \c "in" in SQL.  The field is compared
    with each value of the list as with @ref dp_op_eq().  A record without a value (@ref nothing or @ref null) in the
    field is found neither by the operator nor by its negation with @ref dp_op_not().  A list element without a value
    is equal to no value; the negation of a list with such an element finds no record.  An empty list finds no record
    and its negation finds every record, also in an update or a delete, where a provider can refuse an empty list;
    without a list, the operator and its negation find no record.  It is the same in an expression (see
    @ref AbstractDataProvider::evalGenericCondition()).

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_in() {
    return dp_make_op(DP_SEARCH_OP_IN, argv);
}

#! returns an @ref SearchOperatorInfo hash for the \c "in" operator with the given argument list as the first argument
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_in(name_list)});
    @endcode

    @param args a list of values for the \c "in" operator

    @note For a record or a list element without a value, the result is that of \c "in" in SQL.  The field is compared
    with each value of the list as with @ref dp_op_eq().  A record without a value (@ref nothing or @ref null) in the
    field is found neither by the operator nor by its negation with @ref dp_op_not().  A list element without a value
    is equal to no value; the negation of a list with such an element finds no record.  An empty list finds no record
    and its negation finds every record, also in an update or a delete, where a provider can refuse an empty list;
    without a list, the operator and its negation find no record.  It is the same in an expression (see
    @ref AbstractDataProvider::evalGenericCondition()).

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_in(list<auto> args) {
    return dp_make_op(DP_SEARCH_OP_IN, args);
}

#! returns an @ref SearchOperatorInfo hash for the \c "not" operator
/** @par Example:
    @code{.py}
AbstractDataProviderRecordIterator i = dp.searchRecords({"name": dp_op_not(dp_op_in(200, 300, 500, 9))});
    @endcode

    @note The negation of \c "in" finds no record without a value in the field, and no record at all if a list element
    has no value or if there is no list, as in SQL.  The negation of an empty list,
    <tt>dp_op_not(dp_op_in(()))</tt>, finds every record, also in an update or a delete, where a provider can refuse an
    empty list.

    @return an @ref SearchOperatorInfo hash for use in generic search criteria
*/
public hash<SearchOperatorInfo> sub dp_op_not(hash<auto> arg) {
    return dp_make_op(DP_SEARCH_OP_NOT, arg);
}
#/@}

#! Defines the abstract class for data provider iterators; the destructor releases the iterator
/** this class also implements generic search APIs that can be used to filter record sets for data providers that do
    not support native search / filtering APIs
*/
public class AbstractDataProviderRecordIterator<RecT> [legacy_raw] inherits AbstractIterator<RecT> {
    public {
        #! Default block size
        const DefaultBlockSize = 1000;
    }

    private {
        #! Number of records returned
        int record_count = 0;

        #! Requires result
        bool requires_result;

        #! Max records
        *int max_records;

        #! Record limit
        *int limit;
    }

    #! Creates the object and optionally sets the bulk iteration block size
    constructor(*bool requires_result, *int max_records, *int limit) {
        self.requires_result = requires_result ?? False;
        self.max_records = max_records;
        self.limit = limit;
    }

    #! Returns the number of records returned so far
    int getRecordCount() {
        return record_count;
    }

    #! Returns the 'requires_result' flag
    bool requiresResult() {
        return requires_result;
    }

    #! Returns the 'max_records' value
    *int getMaxRecords() {
        return max_records;
    }

    #! Returns the 'limit' value
    *int getLimit() {
        return limit;
    }

    #! Returns @ref True if the iterator supports bulk operation
    /** @return @ref True if the iterator supports bulk operation

        @note This base class method returns @ref True by default and simulates a bulk iterator
    */
    bool supportsBulkApi() {
        return True;
    }

    #! Returns the bulk data interface if supported
    /** @return the bulk data interface if supported

        @note This base class method returns @ref DefaultBulkRecordInterface by default
    */
    *AbstractDataProviderBulkRecordInterface getBulkApi(int block_size = DefaultBlockSize) {
        # a record that was already returned meets "requires_result"
        return new DefaultBulkRecordInterface(block_size, self, requires_result && !record_count, max_records, limit);
    }

    #! Returns the record description, if available
    /** This base class method returns @ref nothing; reimplement in subclasses to provide a record type
    */
    *hash<string, AbstractDataField> getRecordType() {
    }

    #! Positions the iterator on the next record if possible, returns @ref True if successful
    /** @return @ref True if the iterator was advanced to the next record, @ref False if no more records are available

        @note Calling getValue() after this method returns @ref False results in an exception

        @throw NO-DATA no data available to return and \c requires_result is set
        @throw MAX-RECORDS-EXCEEDED the maximum number of records has been exceeded as set by \c max_records
    */
    bool next() {
        bool rv = nextImpl();
        if (rv) {
            ++record_count;
            if ((max_records > 0) && (record_count > max_records)) {
                # an error of the release follows the error of the stream in the exception
                on_exit lastRecordImpl();
                throw "MAX-RECORDS-EXCEEDED", sprintf("The maximum number of records (max_records = %d) has been "
                    "exceeded", max_records);
            }
            if (limit && (record_count >= limit)) {
                if (record_count > limit) {
                    rv = False;
                }
                lastRecordImpl();
            }
        } else if (!record_count && requires_result) {
            throw "NO-DATA", "No records returrned from the search, but at least one record was required "
                "('requires_result' = True)";
        }
        return rv;
    }

    #! returns a single record if the iterator is valid
    /** @throw INVALID-ITERATOR there is no current record (for example, a generator iterator)
        @throw ITERATOR-ERROR there is no current record in a list-backed iterator
    */
    abstract RecT getValue();

    #! Positions the iterator on the next record if possible, returns @ref True if successful
    /** @return @ref True if the iterator was advanced to the next record, @ref False if no more records are available
    */
    abstract private bool nextImpl();

    #! Called by next() with the last record: it reaches \c limit or exceeds \c max_records
    /** This base class method does nothing.  A subclass that holds a resource for the search, such as a transaction,
        can release it here, also if next() is not called again; getValue() must still return the current record then.

        An exception raised here replaces a \c MAX-RECORDS-EXCEEDED exception.

        @since DataProvider 3.70.1
    */
    private lastRecordImpl() {
    }

    #! Returns the value of the given field in the current record, if the iterator is valid
    /** @param key the name of the field

        @return the value of the given field in the current record, if the iterator is valid

        @throw FIELD-ERROR invalid or unknown field name
    */
    auto doMemberGate(string key) {
        auto record = getValue();
        auto rv = record{key};
        if (!exists rv && !record.hasKey(key)) {
            throw "FIELD-ERROR", sprintf("the current record does not have field %y; valid fields: %y", key,
                keys record);
        }
        return rv;
    }

    #! Checks if the current record matches the search criteria
    /** in case of a hash value, if the hash was created by a generic dp_op_* helper function, then that search
        operation is applied to
        the input, otherwise a recursive partial match with only the keys given in the value to be checked is
        performed
    */
    static bool matchGeneric(hash<auto> record, hash<DataProviderExpression> where_cond,
            *hash<auto> template_context) {
        # only a condition that is true matches; a missing value can make it unknown
        return AbstractDataProvider::evalGenericCondition(record, where_cond, template_context) ?? False;
    }

    #! Validates operator hashes in a generic where hash before any record is read or changed
    static checkGenericWhere(*hash<auto> where_cond, *hash<string, AbstractDataField> record_type) {
        foreach hash<auto> elem in (where_cond.pairIterator()) {
            if (elem.value.typeCode() != NT_HASH
                    || AbstractDataProviderRecordIterator::isTemplateReferenceValue(elem.value)
                    || !elem.value.hasKey("op") || elem.value.op.typeCode() != NT_STRING) {
                continue;
            }
            # As in matchGeneric(), a field's own "op" member denotes literal data only without "arg".
            if (!elem.value.hasKey("arg") && record_type{elem.key}
                    && record_type{elem.key}.getType().getFields(){"op"}) {
                continue;
            }
            AbstractDataProviderRecordIterator::checkGenericOperator(elem.key, elem.value, False);
        }
    }

    #! Validates an operator hash for a field in a generic where condition
    private static checkGenericOperator(string field, hash<auto> cmd, bool require_operator) {
        *hash<auto> op = DefaultGenericSearchOpMap{cmd.op} ?? DefaultGenericSearchOpMap{OperatorAliasMap{cmd.op}};
        if (!cmd.hasKey("arg")) {
            if (op || require_operator) {
                throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", field, cmd.op);
            }
            return;
        }
        if (!op) {
            # Do not echo the unknown operator name: user-supplied condition values must not appear in error messages
            # (checked by ConditionRows.qm checkMarker())
            throw "WHERE-ERROR", sprintf("field %y: unknown operator; known operators: %y", field,
                keys DefaultGenericSearchOpMap);
        }
        if (op.recursive) {
            if (cmd.arg.typeCode() != NT_HASH || !cmd.arg.hasKey("op") || cmd.arg.op.typeCode() != NT_STRING) {
                throw "WHERE-ERROR", sprintf("field %y: the argument of operator %y must be another operator; got "
                    "type %y", field, cmd.op, cmd.arg.type());
            }
            AbstractDataProviderRecordIterator::checkGenericOperator(field, cmd.arg, True);
        }
    }

    #! Checks if the current record matches the search criteria
    /** in case of a hash value, if the hash was created by a generic dp_op_* helper function, then that search
        operation is applied to
        the input, otherwise a recursive partial match with only the keys given in the value to be checked is
        performed; a hash value with \c "op" and \c "arg" where \c "op" is not a known operator raises \c WHERE-ERROR.
        A provider that uses matchGeneric() for updates or deletes should call checkGenericWhere() first so malformed
        operators are refused before any records are read or changed.
    */
    static bool matchGeneric(hash<auto> record, *hash<auto> where_cond,
            *hash<auto> template_context, *hash<string, AbstractDataField> record_type) {
        foreach hash<auto> elem in (where_cond.pairIterator()) {
            # Template references and typed hashdecls without an "op" member are matched directly as values
            if (elem.value.typeCode() == NT_HASH
                    && !AbstractDataProviderRecordIterator::isTemplateReferenceValue(elem.value)
                    && elem.value.hasKey("op") && elem.value.op.typeCode() == NT_STRING) {
                *hash<auto> op = DefaultGenericSearchOpMap{elem.value.op}
                    ?? DefaultGenericSearchOpMap{OperatorAliasMap{elem.value.op}};
                if (!elem.value.hasKey("arg")) {
                    *AbstractDataProviderType type = record_type{elem.key} ? record_type{elem.key}.getType() : NOTHING;
                    if (op && !(type && type.getFields(){"op"})) {
                        throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", elem.key, elem.value.op);
                    }
                    if (!AbstractDataProviderRecordIterator::matchGenericValue(record{elem.key}, elem.value,
                            template_context)) {
                        return False;
                    }
                    continue;
                }
                if (!op) {
                    throw "WHERE-ERROR", sprintf("field %y: unknown operator; known operators: %y", elem.key,
                        keys DefaultGenericSearchOpMap);
                }
                if (!(AbstractDataProviderRecordIterator::evalOperator(elem.key, elem.value, op, record,
                        template_context) ?? False)) {
                    return False;
                }
            } else if (!AbstractDataProviderRecordIterator::matchGenericValue(record{elem.key}, elem.value,
                    template_context)) {
                return False;
            }
        }
        return True;
    }

    #! Evaluates a generic search operator on the field value and record and returns the result
    /** @return the result, or @ref nothing "NOTHING" if a missing value makes it unknown (see
        @ref AbstractDataProvider::evalGenericCondition())
    */
    private static *bool evalOperator(string field, hash<auto> cmd, hash<auto> op, hash<auto> record,
            *hash<auto> template_context) {
        auto field_value = record{field};
        if (op.recursive) {
            if (cmd.arg.typeCode() != NT_HASH || !cmd.arg.hasKey("op") || cmd.arg.op.typeCode() != NT_STRING) {
                throw "WHERE-ERROR", sprintf("field %y: the argument of operator %y must be another operator; got "
                    "type %y", field, cmd.op, cmd.arg.type());
            }
            if (!cmd.arg.hasKey("arg")) {
                throw "WHERE-ERROR", sprintf("field %y: operator %y has no argument", field, cmd.arg.op);
            }
            *hash<auto> op0 = DefaultGenericSearchOpMap{cmd.arg.op}
                ?? DefaultGenericSearchOpMap{OperatorAliasMap{cmd.arg.op}};
            if (!op0) {
                throw "WHERE-ERROR", sprintf("field %y: unknown operator; known operators: %y", field,
                    keys DefaultGenericSearchOpMap);
            }
            field_value = AbstractDataProviderRecordIterator::evalOperator(field, cmd.arg, op0, record,
                template_context);
            # the negation of an unknown result is unknown
            if (!exists field_value) {
                return;
            }
        }
        # Resolve template references in the operator argument
        hash<auto> resolved_cmd = cmd;
        resolved_cmd.arg = AbstractDataProviderRecordIterator::resolveTemplateValue(cmd.arg, template_context);
        string name = DefaultGenericSearchOpMap{cmd.op} ? cmd.op : OperatorAliasMap{cmd.op};
        switch (name) {
            # "no value" in the condition asks if the field has no value
            case DP_SEARCH_OP_EQ:
                return dp_eq3(field_value, resolved_cmd.arg, dp_is_missing(resolved_cmd.arg), template_context);
            case DP_SEARCH_OP_NE:
                return dp_not3(dp_eq3(field_value, resolved_cmd.arg, dp_is_missing(resolved_cmd.arg),
                    template_context));
            case DP_SEARCH_OP_LT:
            case DP_SEARCH_OP_LE:
            case DP_SEARCH_OP_GT:
            case DP_SEARCH_OP_GE:
                return dp_order3(name, field_value, resolved_cmd.arg, template_context);
            case DP_SEARCH_OP_BETWEEN:
                return dp_and3(dp_order3(DP_SEARCH_OP_GE, field_value, resolved_cmd.arg[0], template_context),
                    dp_order3(DP_SEARCH_OP_LE, field_value, resolved_cmd.arg[1], template_context));
            case DP_SEARCH_OP_IN:
                if (resolved_cmd.arg.typeCode() == NT_LIST) {
                    return dp_in3(field_value, resolved_cmd.arg, template_context);
                }
                break;
            case DP_SEARCH_OP_REGEX:
                if (dp_is_missing(field_value)) {
                    # an invalid pattern is an error also for a record without a value
                    op.code(resolved_cmd, "", field, record);
                    return;
                }
                break;
        }
        return op.code(resolved_cmd, field_value, field, record);
    }

    #! Resolves template references in a value
    /** Recursively resolves any @ref DataProviderTemplateReference values found in the input.
        For lists, each element is resolved individually.

        @param val the value to resolve
        @param template_context optional context hash passed through to template callbacks

        @return the resolved value

        @since DataProvider 3.3
    */
    private static auto resolveTemplateValue(auto val, *hash<auto> template_context) {
        if (AbstractDataProviderRecordIterator::isTemplateReferenceValue(val)) {
            return AbstractDataProvider::evalGenericExpressionValue({}, cast<hash<DataProviderTemplateReference>>(val),
                template_context);
        }
        if (val.typeCode() == NT_LIST) {
            return map AbstractDataProviderRecordIterator::resolveTemplateValue($1, template_context), val;
        }
        return val;
    }

    #! Returns True if the value is a typed or normalized template reference hash.
    static bool isTemplateReferenceValue(auto val) {
        return val instanceof hash<DataProviderTemplateReference>
            || (val.typeCode() == NT_HASH
                && val.hasKey("tmpl_context") && val.tmpl_context.typeCode() == NT_STRING
                && val.hasKey("tmpl_value") && val.tmpl_value.typeCode() == NT_STRING
                && val.hasKey("raw") && val.raw.typeCode() == NT_STRING);
    }

    #! Match a single value
    /** in case of a hash value, a recursive partial match with only the keys given in the value to be checked is
        performed
    */
    private static bool matchGenericValue(auto expects, auto val, *hash<auto> template_context) {
        # Resolve template references in the value
        if (AbstractDataProviderRecordIterator::isTemplateReferenceValue(val)) {
            val = AbstractDataProvider::evalGenericExpressionValue({}, cast<hash<DataProviderTemplateReference>>(val),
                template_context);
        }
        if (val.typeCode() == NT_HASH) {
            # in case of a hash, do a recursive partial match with only the given keys
            foreach hash<auto> i in (val.pairIterator()) {
                if (!AbstractDataProviderRecordIterator::matchGenericValue(expects{i.key}, i.value,
                        template_context)) {
                    return False;
                }
            }
            return True;
        }
        # "no value" in the condition asks if the field has no value
        return dp_eq3(expects, val, dp_is_missing(val), template_context) ?? False;
    }
}
}
