# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataProvider typed query object, planner, 3VL evaluator, accumulator, and local executor

/* DataProviderQuery.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Aggregate functions supported in @ref DataProviderQueryOutput
/** @since %DataProvider 3.77
*/
public enum DataProviderAggregate : string {
    #! Count all records in the group (takes no expression)
    Count = "count",
    #! Count non-null, non-missing values of the expression
    CountValues = "count_values",
    #! Count distinct non-null, non-missing values of the expression
    CountDistinct = "count_distinct",
    #! Exact numeric sum (exact @c number for @c int / @c number inputs; @c float if any @c float is present)
    Sum = "sum",
    #! Average computed as @c Sum / @c CountValues (20 significant digits half-up for exact inputs)
    Avg = "avg",
    #! Minimum non-null, non-missing value
    Min = "min",
    #! Maximum non-null, non-missing value
    Max = "max",
}

#! Output column specification for a @ref DataProviderQuery
/** @since %DataProvider 3.77
*/
public hashdecl DataProviderQueryOutput {
    #! Unique output field name
    string name;
    #! A field reference (@ref DataProviderFieldReference), expression (@ref DataProviderExpression), or literal value;
    #! must not be given for @ref DataProviderAggregate::Count
    auto expression;
    #! Optional aggregate function
    *enum<DataProviderAggregate> aggregate;
}

#! Ordering specification for a @ref DataProviderQuery
/** @since %DataProvider 3.77
*/
public hashdecl DataProviderQueryOrder {
    #! Output field name to sort by (null and missing values always sort last)
    string name;
    #! @ref True for descending order, @ref False (default) for ascending order
    bool desc = False;
}

#! Typed query specification for @ref AbstractDataProvider::planQuery() and @ref AbstractDataProvider::searchQuery()
/** Clauses are evaluated in this order wherever they execute:
    1. \c where_cond (SQL three-valued logic)
    2. \c group_by and aggregates with their output names (if grouped), or \c output expressions (if ungrouped)
    3. \c having (only for grouped/aggregate queries; references only group keys and aggregate output names)
    4. \c order_by (nulls last, ascending and descending)
    5. \c offset
    6. \c limit

    @par Supported Local Operators
    Local query evaluation supports: logical \c &&, \c ||, \c ! (SQL 3VL); \c exists; comparisons \c ==, \c !=,
    \c <, \c <=, \c >, \c >=, \c in, \c between; regex \c regex-match, \c regex-nmatch; and scalar arithmetic
    \c +, \c -, \c *, \c / with SQL NULL propagation. All other operators and invalid argument counts are refused
    by @ref AbstractDataProvider::planQuery() before any records are read.

    @par NaN and Mixed Numeric Semantics
    - **NaN:** In a condition (\c where_cond or \c having), any comparison (\c ==, \c !=, \c <, \c <=, \c >, \c >=,
      \c in, \c between) with \c NaN (either @c float or @c number) evaluates to @ref False. For @c order_by, @c Min,
      and @c Max, all @c NaN values are treated as a single value that sorts after all numbers (including \c +Inf) and
      before \c NULL. For @c group_by and @c CountDistinct, all @c NaN values form one group / distinct value.
    - **Float vs. int/number:** In a condition (\c where_cond or \c having), comparing a @c float with an @c int or
      @c number compares as @c float (matching Qore, legacy local search, and SQL databases). For @c order_by, @c Min,
      @c Max, @c group_by, and @c CountDistinct, exact numeric values (@c number) are used consistently so that all
      five operations agree and ordering is strictly transitive (for example, \c 9007199254740993 and
      \c 9007199254740992.0 are distinct, and \c 0.1 and \c 0.1n are distinct).
    - **Average rounding:** Exact @c Avg computes the quotient \c Sum / \c CountValues on the exact @c number sum and
      count, rounded to 20 significant digits half-away-from-zero without intermediate fixed-precision text formatting.

    @par Unsupported Features
    - Joins (single-source or cross-provider)
    - Subqueries, set operators, and window functions
    - \c DISTINCT outside @ref DataProviderAggregate::CountDistinct
    - Expression \c group_by (only @ref DataProviderFieldReference is supported)
    - Post-aggregation computed expressions in \c output (grouped \c output may contain only \c group_by fields and
      aggregates)
    - \c first and \c last aggregates (not part of @ref DataProviderAggregate)
    - Streaming \c group_by or \c order_by (local grouping and ordering materialize within \c max_groups / \c max_bytes)

    @since %DataProvider 3.77
*/
public hashdecl DataProviderQuery {
    #! Optional filter condition (evaluated with SQL three-valued logic)
    *hash<DataProviderExpression> where_cond;
    #! Optional output field list; when omitted, all source fields are returned (disallowed with @ref group_by or aggregates)
    *list<hash<DataProviderQueryOutput>> output;
    #! Optional grouping field references
    *list<hash<DataProviderFieldReference>> group_by;
    #! Optional post-aggregation filter condition (may reference only group keys and aggregate output names)
    *hash<DataProviderExpression> having;
    #! Optional ordering specification (references output names)
    *list<hash<DataProviderQueryOrder>> order_by;
    #! Optional maximum number of output records (>= 0; 0 returns no records without reading the source)
    *int limit;
    #! Optional number of output records to skip (>= 0)
    *int offset;
}

#! Execution options for @ref AbstractDataProvider::planQuery() and @ref AbstractDataProvider::searchQuery()
/** Local work (local condition filtering, grouping, ordering, or residual limits) is disabled by default.

    @since %DataProvider 3.77
*/
public hashdecl DataProviderQueryOptions {
    #! Allow local execution of clauses that the source cannot execute natively (default @ref False)
    bool allow_local = False;
    #! Use the source's text comparison and ordering rules for the whole query; refuses any local text work
    bool source_text = False;
    #! Maximum number of records read from the source for local work; required when @ref allow_local is @ref True
    *int max_scan_records;
    #! Maximum number of groups held in memory during local aggregation
    *int max_groups;
    #! Maximum estimated memory in bytes held by local group/sort/distinct state
    *int max_bytes;
    #! Maximum number of requests issued to the source (refused if the source cannot count requests)
    *int max_requests;
    #! Maximum wall-clock duration for query execution
    *timeout max_time;
}

#! Exact query capabilities declared by a data provider
/** What a provider does not declare is not trusted. The default capabilities returned by
    @ref AbstractDataProvider::getQueryCapabilities() declare no native query support and
    \c complete_results = @ref False.

    @since %DataProvider 3.77
*/
public hashdecl DataProviderQueryCapabilities {
    #! @ref True if reading this provider always yields the complete result set without silent truncation
    bool complete_results = False;
    #! @ref True if the source can evaluate pushed @c where_cond conjuncts with exact query semantics
    bool supports_where = False;
    #! @ref True if the source can project @c output fields natively
    bool supports_output = False;
    #! @ref True if the source can group with exact null-group semantics
    bool supports_group_by = False;
    #! @ref True if the source can evaluate @c having natively with exact query semantics
    bool supports_having = False;
    #! @ref True if the source can order results natively
    bool supports_order_by = False;
    #! @ref True if the source supports mixed ascending/descending directions in @c order_by
    bool supports_mixed_order_direction = False;
    #! @ref True if the source orders nulls last for both ascending and descending directions
    bool supports_nulls_last = False;
    #! @ref True if the source supports native @c limit
    bool supports_limit = False;
    #! @ref True if the source supports native @c offset
    bool supports_offset = False;
    #! @ref True if the source compares and orders text by exact code points
    bool supports_exact_text = False;
    #! @ref True if the source computes exact decimal sums without integer overflow
    bool supports_exact_decimal_sum = False;
    #! @ref True if the source can count and enforce @c max_requests
    bool supports_count_requests = False;
    #! DPQL expression operator names supported natively by the source with exact query semantics
    *hash<string, bool> supported_operators;
    #! Aggregate names (from @ref DataProviderAggregate) supported natively by the source
    *hash<string, bool> supported_aggregates;
    #! Largest list size supported natively for @c in expressions
    *int max_in_list;
}

#! One step in a @ref DataProviderQueryPlan
/** @since %DataProvider 3.77
*/
public hashdecl DataProviderQueryStep {
    #! Where the step executes: \c "source" or \c "local"
    string location;
    #! Clause kind: \c "condition", \c "output", \c "group", \c "having", \c "order", \c "offset", or \c "limit"
    string kind;
    #! Human-readable description of the step (without raw query values for general logging safety)
    string detail;
}

#! A refusal or validation problem reported by @ref AbstractDataProvider::planQuery()
/** @since %DataProvider 3.77
*/
public hashdecl DataProviderQueryProblem {
    #! Stable machine-readable problem code
    string code;
    #! Human-readable explanation
    string desc;
}

#! Execution plan produced by @ref AbstractDataProvider::planQuery()
/** @since %DataProvider 3.77
*/
public hashdecl DataProviderQueryPlan {
    #! @ref True if the query can be executed under the given options and provider capabilities
    bool executable;
    #! Ordered execution steps
    list<hash<DataProviderQueryStep>> steps = ();
    #! Refusal reasons when @ref executable is @ref False
    *list<hash<DataProviderQueryProblem>> problems;
    #! Non-fatal warnings (for example, @c limit or @c offset without @c order_by)
    *list<string> warnings;
    #! Internal execution descriptor consumed by @ref AbstractDataProvider::searchQuery() so plan and run cannot differ
    *hash<auto> execution_spec;
}

#! Search options that conflict with @ref DataProviderQuery clauses and are refused when passed alongside a query
/** @since %DataProvider 3.77
*/
public const DataProviderQueryConflictingSearchOptions = {
    "columns": True,
    "limit": True,
    "offset": True,
    "orderby": True,
    "orderby_desc": True,
    "orderbydesc": True,
    "groupby": True,
    "having": True,
    "projection": True,
    "sort": True,
    "skip": True,
};

#! Query-level SQL three-valued logic evaluator and value comparison helper
/** Implements the exact query semantics for @ref DataProviderQuery without modifying the existing
    single-condition evaluation rules of @ref AbstractDataProvider::evalGenericExpressionValue().

    @since %DataProvider 3.77
*/
public class DataProviderQueryEvaluator {
    public {
        #! Number of significant digits used when computing exact decimal @c Avg (half away from zero)
        const AvgSignificantDigits = 20;

        #! Operators supported by the local 3VL query evaluator with their allowed (min_args, max_args; -1 = variadic)
        const SupportedLocalOperators = {
            DP_OP_AND: {"min": 1, "max": -1},
            DP_OP_OR: {"min": 1, "max": -1},
            DP_SEARCH_OP_NOT: {"min": 1, "max": 1},
            DP_OP_EXISTS: {"min": 1, "max": 1},
            DP_SEARCH_OP_EQ: {"min": 2, "max": 2},
            DP_SEARCH_OP_NE: {"min": 2, "max": 2},
            DP_SEARCH_OP_LT: {"min": 2, "max": 2},
            DP_SEARCH_OP_LE: {"min": 2, "max": 2},
            DP_SEARCH_OP_GT: {"min": 2, "max": 2},
            DP_SEARCH_OP_GE: {"min": 2, "max": 2},
            DP_SEARCH_OP_IN: {"min": 2, "max": -1},
            DP_SEARCH_OP_BETWEEN: {"min": 3, "max": 3},
            DP_OP_REGEX_MATCH: {"min": 2, "max": 3},
            DP_OP_REGEX_NMATCH: {"min": 2, "max": 3},
            DP_OP_PLUS: {"min": 2, "max": 2},
            DP_OP_MINUS: {"min": 2, "max": 2},
            DP_OP_MULT: {"min": 2, "max": 2},
            DP_OP_DIV: {"min": 2, "max": 2},
        };
    }

    #! Evaluates a boolean condition under SQL three-valued logic
    /** @return @ref True, @ref False, or @ref nothing (representing SQL *unknown*)
    */
    static *bool evalCondition(hash<auto> rec, hash<DataProviderExpression> exp) {
        auto v = evalValue(rec, exp);
        if (!exists v || v === NULL) {
            return NOTHING;
        }
        return boolean(v);
    }

    #! Evaluates a query expression, field reference, or literal against a record
    static auto evalValue(hash<auto> rec, auto node) {
        if (!exists node) {
            return NOTHING;
        }
        if (node instanceof hash<DataProviderFieldReference>) {
            return readFieldValue(rec, cast<hash<DataProviderFieldReference>>(node));
        }
        if (node instanceof hash<DataProviderExpression>) {
            return evalExpression(rec, cast<hash<DataProviderExpression>>(node));
        }
        return node;
    }

    #! Reads a field path from a record, returning @ref nothing if missing and @c NULL if present with value @c NULL
    static auto readFieldValue(hash<auto> rec, hash<DataProviderFieldReference> fref) {
        list<string> parts = fref.field_path ?? AbstractDataProvider::getFieldPath(fref.field);
        auto cur = rec;
        foreach string seg in (parts) {
            if (cur.typeCode() != NT_HASH || !cur.hasKey(seg)) {
                return NOTHING;
            }
            cur = cur{seg};
        }
        return cur;
    }

    #! Returns @ref True if the field path exists in the record (even if its value is @c NULL)
    static bool fieldExists(hash<auto> rec, hash<DataProviderFieldReference> fref) {
        list<string> parts = fref.field_path ?? AbstractDataProvider::getFieldPath(fref.field);
        auto cur = rec;
        foreach string seg in (parts) {
            if (cur.typeCode() != NT_HASH || !cur.hasKey(seg)) {
                return False;
            }
            cur = cur{seg};
        }
        return True;
    }

    #! Returns @ref True if a value is null or missing
    static bool isNullOrMissing(auto v) {
        return !exists v || v === NULL;
    }

    #! Returns @ref True if an AST argument is a literal @c NULL
    static bool isNullLiteral(auto arg) {
        return arg.typeCode() == NT_NULL;
    }

    #! Returns @ref True if a numeric value is NaN (float or number)
    static bool isNanValue(auto v) {
        int t = v.typeCode();
        return (t == NT_FLOAT && v.nanp()) || (t == NT_NUMBER && v.nanp());
    }

    #! Compares two non-null values in a condition (where_cond / having)
    /** If either numeric operand is @c float, compares as @c float (matching Qore and SQL).
        Returns @ref nothing if types are incompatible; NaN is handled separately by callers (evaluates to @ref False).
    */
    static *int compareValuesCondition(auto a, auto b) {
        if (isNullOrMissing(a) || isNullOrMissing(b)) {
            return NOTHING;
        }
        int ta = a.typeCode();
        int tb = b.typeCode();
        if ((ta == NT_INT || ta == NT_FLOAT || ta == NT_NUMBER)
                && (tb == NT_INT || tb == NT_FLOAT || tb == NT_NUMBER)) {
            if (isNanValue(a) || isNanValue(b)) {
                return NOTHING;
            }
            if (ta == NT_FLOAT || tb == NT_FLOAT) {
                float fa = float(a);
                float fb = float(b);
                if (fa < fb) {
                    return -1;
                }
                if (fa > fb) {
                    return 1;
                }
                return 0;
            }
            number na = ta == NT_NUMBER ? a : number(a);
            number nb = tb == NT_NUMBER ? b : number(b);
            if (na < nb) {
                return -1;
            }
            if (na > nb) {
                return 1;
            }
            return 0;
        }
        return compareNonNumeric(a, b, ta, tb);
    }

    #! Compares two non-null values by exact value for ORDER BY, MIN, MAX, GROUP BY, and COUNT(DISTINCT)
    /** Numeric values (@c int, @c float, @c number) are compared by exact mathematical value (@c number) without
        narrowing @c int or @c number to @c float, matching @ref canonicalValueKey(). All @c NaN values are treated
        as one value that sorts after all numbers (including +Inf) and before NULL.

        @return -1, 0, or 1 if comparable; @ref nothing if the types are incompatible
    */
    static *int compareValues(auto a, auto b) {
        if (isNullOrMissing(a) || isNullOrMissing(b)) {
            return NOTHING;
        }
        int ta = a.typeCode();
        int tb = b.typeCode();
        if ((ta == NT_INT || ta == NT_FLOAT || ta == NT_NUMBER)
                && (tb == NT_INT || tb == NT_FLOAT || tb == NT_NUMBER)) {
            bool nana = isNanValue(a);
            bool nanb = isNanValue(b);
            if (nana && nanb) {
                return 0;
            }
            if (nana) {
                return 1;
            }
            if (nanb) {
                return -1;
            }
            number na = ta == NT_NUMBER ? a : number(a);
            number nb = tb == NT_NUMBER ? b : number(b);
            if (na < nb) {
                return -1;
            }
            if (na > nb) {
                return 1;
            }
            return 0;
        }
        return compareNonNumeric(a, b, ta, tb);
    }

    private static *int compareNonNumeric(auto a, auto b, int ta, int tb) {
        if (ta != tb) {
            return NOTHING;
        }
        if (ta == NT_STRING) {
            # Exact code-point comparison (UTF-8 byte order equals Unicode code-point order)
            return a <=> b;
        }
        if (ta == NT_DATE) {
            return a <=> b;
        }
        if (ta == NT_BOOLEAN) {
            if (a == b) {
                return 0;
            }
            return a ? 1 : -1;
        }
        if (ta == NT_BINARY) {
            return a <=> b;
        }
        return NOTHING;
    }

    #! Compares two values for sorting with null/missing always last (both ascending and descending)
    static int compareForSort(auto a, auto b, bool desc) {
        bool na = isNullOrMissing(a);
        bool nb = isNullOrMissing(b);
        if (na && nb) {
            return 0;
        }
        if (na) {
            return 1;
        }
        if (nb) {
            return -1;
        }
        *int c = compareValues(a, b);
        if (!exists c) {
            # Deterministic fallback for incomparable dynamic types: compare by type name
            c = a.type() <=> b.type();
        }
        return desc ? -c : c;
    }

    #! Returns a canonical string key for a value under query equality semantics
    static string canonicalValueKey(auto v) {
        if (isNullOrMissing(v)) {
            return "N";
        }
        int t = v.typeCode();
        if (t == NT_INT) {
            return v == 0 ? "n:0" : ("n:" + number(v).toStringRoundTrip(True));
        }
        if (t == NT_NUMBER) {
            if (v.nanp()) {
                return "f:NaN";
            }
            if (v.infp()) {
                return v < 0n ? "f:-Inf" : "f:+Inf";
            }
            return v == 0n ? "n:0" : ("n:" + v.toStringRoundTrip(True));
        }
        if (t == NT_FLOAT) {
            if (v.nanp()) {
                return "f:NaN";
            }
            if (v.infp()) {
                return v < 0.0 ? "f:-Inf" : "f:+Inf";
            }
            return v == 0.0 ? "n:0" : ("n:" + number(v).toStringRoundTrip(True));
        }
        if (t == NT_STRING) {
            return "s:" + string(v.size()) + ":" + v;
        }
        if (t == NT_BOOLEAN) {
            return v ? "b:1" : "b:0";
        }
        if (t == NT_DATE) {
            return "d:" + string(get_epoch_seconds(v)) + "." + sprintf("%06d", v.microseconds());
        }
        if (t == NT_BINARY) {
            return "x:" + v.toHex();
        }
        return "o:" + v.type() + ":" + sprintf("%y", v);
    }

    #! Computes exact power of 10 as a @c number via repeated squaring (no text formatting)
    private static number pow10n(int exp) {
        if (exp == 0) {
            return 1n;
        }
        bool neg = exp < 0;
        int e = neg ? -exp : exp;
        number res = 1n;
        number base = 10n;
        while (e > 0) {
            if (e & 1) {
                res *= base;
            }
            e >>= 1;
            if (e > 0) {
                base *= base;
            }
        }
        return neg ? (1n / res) : res;
    }

    #! Computes exact quotient \a num / \a denom rounded to \a sig_digits significant digits half-away-from-zero
    /** Uses exact scaled integer/number remainder comparison with no intermediate fixed-digit text formatting,
        so no double-rounding can occur. Non-finite inputs propagate as-is.
    */
    static number exactAvgHalfUp(number num, int denom, int sig_digits = AvgSignificantDigits) {
        if (num.nanp() || num.infp()) {
            return num;
        }
        if (num == 0n) {
            return 0n;
        }
        bool neg = num < 0n;
        number anum = neg ? -num : num;
        number d = number(denom);
        # Determine exact base-10 exponent floor(log10(anum / d)) on MPFR number (no float narrowing!)
        int exp = int(floor(log10(anum / d)));
        number ten_sig = pow10n(sig_digits);
        number ten_sig_m1 = pow10n(sig_digits - 1);
        int scale_exp = sig_digits - 1 - exp;
        number num_s = scale_exp >= 0 ? (anum * pow10n(scale_exp)) : anum;
        number den_s = scale_exp >= 0 ? d : (d * pow10n(-scale_exp));
        number q_int = floor(num_s / den_s);
        # Exact boundary adjustment so ten_sig_m1 <= q_int < ten_sig (bounded loop)
        int guard = 0;
        while (q_int >= ten_sig && guard < 8) {
            ++guard;
            --scale_exp;
            num_s = scale_exp >= 0 ? (anum * pow10n(scale_exp)) : anum;
            den_s = scale_exp >= 0 ? d : (d * pow10n(-scale_exp));
            q_int = floor(num_s / den_s);
        }
        guard = 0;
        while (q_int < ten_sig_m1 && guard < 8) {
            ++guard;
            ++scale_exp;
            num_s = scale_exp >= 0 ? (anum * pow10n(scale_exp)) : anum;
            den_s = scale_exp >= 0 ? d : (d * pow10n(-scale_exp));
            q_int = floor(num_s / den_s);
        }
        number rem = num_s - q_int * den_s;
        if (rem * 2n >= den_s) {
            q_int += 1n;
            if (q_int >= ten_sig) {
                q_int = ten_sig_m1;
                --scale_exp;
            }
        }
        # q_int is an exact sig_digits-digit integer already rounded half-away-from-zero; construct standard-precision number
        string digits = sprintf("%.0f", q_int);
        return number((neg ? "-" : "") + digits + (scale_exp != 0 ? ("e" + string(-scale_exp)) : ""));
    }

    #! Rounds a @c number value to \a sig_digits significant digits using half-away-from-zero rounding
    static number roundSignificantHalfUp(number val, int sig_digits = AvgSignificantDigits) {
        return exactAvgHalfUp(val, 1, sig_digits);
    }

    #! Estimates memory footprint in bytes of a Qore value for @c max_bytes enforcement
    static int estimateBytes(auto v, int depth = 0) {
        if (depth > 16 || !exists v || v === NULL) {
            return 16;
        }
        int t = v.typeCode();
        if (t == NT_STRING) {
            return 32 + v.size();
        }
        if (t == NT_BINARY) {
            return 32 + v.size();
        }
        if (t == NT_INT || t == NT_FLOAT || t == NT_BOOLEAN || t == NT_DATE) {
            return 24;
        }
        if (t == NT_NUMBER) {
            return 48;
        }
        if (t == NT_LIST) {
            int sz = 40;
            foreach auto elem in (v) {
                sz += estimateBytes(elem, depth + 1);
            }
            return sz;
        }
        if (t == NT_HASH) {
            int sz = 64;
            foreach hash<auto> i in (v.pairIterator()) {
                sz += 32 + i.key.size() + estimateBytes(i.value, depth + 1);
            }
            return sz;
        }
        return 64;
    }

    #! Evaluates a single DataProviderExpression under SQL 3VL query rules
    private static auto evalExpression(hash<auto> rec, hash<DataProviderExpression> exp) {
        string op = exp.exp;
        list<auto> args = exp.args;

        # Logical AND (3VL): False dominates unknown
        if (op == DP_OP_AND) {
            bool has_unknown = False;
            foreach auto arg in (args) {
                auto v = evalValue(rec, arg);
                if (isNullOrMissing(v)) {
                    has_unknown = True;
                } else if (!boolean(v)) {
                    return False;
                }
            }
            return has_unknown ? NOTHING : True;
        }

        # Logical OR (3VL): True dominates unknown
        if (op == DP_OP_OR) {
            bool has_unknown = False;
            foreach auto arg in (args) {
                auto v = evalValue(rec, arg);
                if (isNullOrMissing(v)) {
                    has_unknown = True;
                } else if (boolean(v)) {
                    return True;
                }
            }
            return has_unknown ? NOTHING : False;
        }

        # Logical NOT (3VL): !unknown is unknown
        if (op == DP_SEARCH_OP_NOT) {
            auto v = evalValue(rec, args[0]);
            if (isNullOrMissing(v)) {
                return NOTHING;
            }
            return !boolean(v);
        }

        # Field existence check: True for present NULL, False for missing
        if (op == DP_OP_EXISTS) {
            if (args[0] instanceof hash<DataProviderFieldReference>) {
                return fieldExists(rec, cast<hash<DataProviderFieldReference>>(args[0]));
            }
            return exists evalValue(rec, args[0]);
        }

        # Equality: only literal NULL tests for null or missing; NULL yields UNKNOWN before NaN -> False
        if (op == DP_SEARCH_OP_EQ) {
            if (isNullLiteral(args[1])) {
                return isNullOrMissing(evalValue(rec, args[0]));
            }
            if (isNullLiteral(args[0])) {
                return isNullOrMissing(evalValue(rec, args[1]));
            }
            auto va = evalValue(rec, args[0]);
            auto vb = evalValue(rec, args[1]);
            if (isNullOrMissing(va) || isNullOrMissing(vb)) {
                return NOTHING;
            }
            if (isNanValue(va) || isNanValue(vb)) {
                return False;
            }
            *int c = compareValuesCondition(va, vb);
            return exists c ? (c == 0) : NOTHING;
        }

        # Inequality: only literal NULL tests for non-null; NULL yields UNKNOWN before NaN -> False
        if (op == DP_SEARCH_OP_NE) {
            if (isNullLiteral(args[1])) {
                return !isNullOrMissing(evalValue(rec, args[0]));
            }
            if (isNullLiteral(args[0])) {
                return !isNullOrMissing(evalValue(rec, args[1]));
            }
            auto va = evalValue(rec, args[0]);
            auto vb = evalValue(rec, args[1]);
            if (isNullOrMissing(va) || isNullOrMissing(vb)) {
                return NOTHING;
            }
            if (isNanValue(va) || isNanValue(vb)) {
                return False;
            }
            *int c = compareValuesCondition(va, vb);
            return exists c ? (c != 0) : NOTHING;
        }

        # Ordering comparisons: NULL yields UNKNOWN before NaN -> False
        if (op == DP_SEARCH_OP_LT || op == DP_SEARCH_OP_LE || op == DP_SEARCH_OP_GT || op == DP_SEARCH_OP_GE) {
            auto va = evalValue(rec, args[0]);
            auto vb = evalValue(rec, args[1]);
            if (isNullOrMissing(va) || isNullOrMissing(vb)) {
                return NOTHING;
            }
            if (isNanValue(va) || isNanValue(vb)) {
                return False;
            }
            *int c = compareValuesCondition(va, vb);
            if (!exists c) {
                return NOTHING;
            }
            if (op == DP_SEARCH_OP_LT) {
                return c < 0;
            }
            if (op == DP_SEARCH_OP_LE) {
                return c <= 0;
            }
            if (op == DP_SEARCH_OP_GT) {
                return c > 0;
            }
            return c >= 0;
        }

        # IN (3VL): empty list is always False (even for NULL LHS); NaN never matches (False);
        # else True if equal to any non-null element; else unknown if lhs or any element is null; else False
        if (op == DP_SEARCH_OP_IN) {
            auto rhs_raw = args.size() == 2 ? evalValue(rec, args[1]) : (map evalValue(rec, $1), args[1..]);
            list<auto> items = rhs_raw.typeCode() == NT_LIST ? rhs_raw : (rhs_raw,);
            if (!items) {
                return False;
            }
            auto lhs = evalValue(rec, args[0]);
            if (isNullOrMissing(lhs)) {
                return NOTHING;
            }
            if (isNanValue(lhs)) {
                return False;
            }
            bool has_unknown = False;
            foreach auto item in (items) {
                if (isNullOrMissing(item)) {
                    has_unknown = True;
                    continue;
                }
                if (isNanValue(item)) {
                    continue;
                }
                *int c = compareValuesCondition(lhs, item);
                if (!exists c) {
                    has_unknown = True;
                } else if (c == 0) {
                    return True;
                }
            }
            return has_unknown ? NOTHING : False;
        }

        # BETWEEN (3VL): (x >= lo) && (x <= hi), where NULL yields UNKNOWN before NaN -> False
        if (op == DP_SEARCH_OP_BETWEEN) {
            auto x = evalValue(rec, args[0]);
            auto lo = evalValue(rec, args[1]);
            auto hi = evalValue(rec, args[2]);
            *bool ge_lo;
            if (isNullOrMissing(x) || isNullOrMissing(lo)) {
                ge_lo = NOTHING;
            } else if (isNanValue(x) || isNanValue(lo)) {
                ge_lo = False;
            } else {
                *int clo = compareValuesCondition(x, lo);
                ge_lo = exists clo ? (clo >= 0) : NOTHING;
            }
            *bool le_hi;
            if (isNullOrMissing(x) || isNullOrMissing(hi)) {
                le_hi = NOTHING;
            } else if (isNanValue(x) || isNanValue(hi)) {
                le_hi = False;
            } else {
                *int chi = compareValuesCondition(x, hi);
                le_hi = exists chi ? (chi <= 0) : NOTHING;
            }
            if (ge_lo === False || le_hi === False) {
                return False;
            }
            if (!exists ge_lo || !exists le_hi) {
                return NOTHING;
            }
            return True;
        }

        # Regex match
        if (op == DP_OP_REGEX_MATCH || op == DP_OP_REGEX_NMATCH) {
            auto lhs = evalValue(rec, args[0]);
            auto pat = evalValue(rec, args[1]);
            if (isNullOrMissing(lhs) || isNullOrMissing(pat)) {
                return NOTHING;
            }
            if (lhs.typeCode() != NT_STRING || pat.typeCode() != NT_STRING) {
                return NOTHING;
            }
            int flags = 0;
            if (args.size() > 2) {
                auto opts = evalValue(rec, args[2]);
                if (opts.typeCode() == NT_LIST) {
                    foreach auto opt in (opts) {
                        if (opt == "i" || opt == "RE_Caseless") {
                            flags |= RE_Caseless;
                        } else if (opt == "m" || opt == "RE_MultiLine") {
                            flags |= RE_MultiLine;
                        } else if (opt == "s" || opt == "RE_DotAll") {
                            flags |= RE_DotAll;
                        } else if (opt == "x" || opt == "RE_Extended") {
                            flags |= RE_Extended;
                        } else if (opt == "u" || opt == "RE_Unicode") {
                            flags |= RE_Unicode;
                        }
                    }
                }
            }
            bool matched = regex(lhs, pat, flags);
            return op == DP_OP_REGEX_NMATCH ? !matched : matched;
        }

        # Arithmetic operators with SQL NULL propagation
        if (op == DP_OP_PLUS || op == DP_OP_MINUS || op == DP_OP_MULT || op == DP_OP_DIV) {
            auto lhs = evalValue(rec, args[0]);
            auto rhs = evalValue(rec, args[1]);
            if (isNullOrMissing(lhs) || isNullOrMissing(rhs)) {
                return NOTHING;
            }
            if (op == DP_OP_PLUS) {
                return dp_add(lhs, rhs);
            }
            if (op == DP_OP_MINUS) {
                return dp_sub(lhs, rhs);
            }
            if (op == DP_OP_MULT) {
                return dp_mul(lhs, rhs);
            }
            return dp_div(lhs, rhs);
        }

        throw "UNSUPPORTED-OPERATOR",
            sprintf("operator %y is not supported by the local query evaluator", op);
    }
}

#! Shared exact-decimal group accumulator used by @ref DataProviderQueryExecutor and @ref QoreGroupByProcessor
/** Enforces @c max_groups and @c max_bytes BEFORE storing new state in memory, throwing
    @c QUERY-LIMIT-EXCEEDED when a limit would be exceeded.

    @since %DataProvider 3.77
*/
public class DataProviderQueryAccumulator {
    private {
        #! Output specifications (group keys and aggregates)
        list<hash<DataProviderQueryOutput>> output_specs;
        #! Grouping field references (empty when aggregating all records into one group)
        list<hash<DataProviderFieldReference>> group_by;
        #! Map from group field name to its output name(s)
        hash<string, list<string>> group_field_to_outputs;
        #! Whether any aggregate is present
        bool has_aggregates = False;
        #! Optional limit on number of groups
        *int max_groups;
        #! Optional limit on estimated memory bytes
        *int max_bytes;
        #! Current estimated memory usage in bytes
        int used_bytes = 0;
        #! Accumulated groups keyed by canonical group key string
        hash<string, hash<auto!>> groups;
        #! Distinct-value sets kept outside \c groups so count_distinct() updates in place without copy-on-write
        hash<string, hash<string, hash<string, bool>>> distinct_seen = {};
        #! Group key insertion order for deterministic iteration
        list<string> group_order = ();
        #! Number of input records accumulated
        int input_count = 0;
        #! If True, records with a missing group_by field are skipped (for QoreGroupByProcessor exact=True, null_groups=False)
        bool skip_missing_groups = False;
    }

    #! Creates an accumulator for a query's grouping and output specifications
    constructor(list<hash<DataProviderQueryOutput>> output_specs,
            *list<hash<DataProviderFieldReference>> group_by,
            *int max_groups, *int max_bytes, bool skip_missing_groups = False) {
        self.output_specs = output_specs;
        self.group_by = group_by ?? ();
        self.max_groups = max_groups;
        self.max_bytes = max_bytes;
        self.skip_missing_groups = skip_missing_groups;
        foreach hash<DataProviderQueryOutput> spec in (output_specs) {
            if (exists spec.aggregate) {
                has_aggregates = True;
            } else if (spec.expression instanceof hash<DataProviderFieldReference>) {
                string fname = cast<hash<DataProviderFieldReference>>(spec.expression).field;
                push group_field_to_outputs{fname}, spec.name;
            }
        }
    }

    #! Accumulates one record, enforcing @c max_groups and @c max_bytes before retaining state
    addRecord(hash<auto> rec) {
        ++input_count;
        # Compute group key and group values (missing and NULL form one group with NULL value)
        string gkey = "";
        hash<string, auto> gvals;
        if (group_by) {
            list<string> key_parts = ();
            foreach hash<DataProviderFieldReference> gf in (group_by) {
                auto val = DataProviderQueryEvaluator::readFieldValue(rec, gf);
                if (skip_missing_groups && !exists val) {
                    return;
                }
                if (DataProviderQueryEvaluator::isNullOrMissing(val)) {
                    val = NULL;
                }
                gvals{gf.field} = val;
                push key_parts, DataProviderQueryEvaluator::canonicalValueKey(val);
            }
            gkey = key_parts.join("\0");
        }

        bool is_new_group = !groups.hasKey(gkey);
        if (is_new_group) {
            if (exists max_groups && groups.size() >= max_groups) {
                throw "QUERY-LIMIT-EXCEEDED",
                    sprintf("query exceeded max_groups limit of %d", max_groups),
                    {"limit": "max_groups", "max": max_groups, "side": "local", "count": groups.size() + 1};
            }
            int grp_bytes = 96 + gkey.size() + DataProviderQueryEvaluator::estimateBytes(gvals)
                + output_specs.size() * 64;
            if (exists max_bytes && used_bytes + grp_bytes > max_bytes) {
                throw "QUERY-LIMIT-EXCEEDED",
                    sprintf("query exceeded max_bytes limit of %d", max_bytes),
                    {"limit": "max_bytes", "max": max_bytes, "side": "local", "count": used_bytes + grp_bytes};
            }
            # Pre-check distinct value bytes for the first record before committing the group
            hash<auto!> new_grp = {
                "group_values": gvals,
                "record_count": 0,
                "agg": initGroupAggs(),
            };
            int extra_bytes = updateGroupAggs(gkey, \new_grp, rec, used_bytes + grp_bytes);
            used_bytes += grp_bytes + extra_bytes;
            groups{gkey} = new_grp;
            push group_order, gkey;
        } else {
            hash<auto!> grp = groups{gkey};
            int extra_bytes = updateGroupAggs(gkey, \grp, rec, used_bytes);
            used_bytes += extra_bytes;
            groups{gkey} = grp;
        }
    }

    #! Returns the finalized grouped records
    list<hash<auto>> finish() {
        # Without group_by, an aggregate query produces one record even for 0 input records
        if (!groups && !group_by && has_aggregates) {
            hash<auto!> empty_grp = {
                "group_values": {},
                "record_count": 0,
                "agg": initGroupAggs(),
            };
            return (buildOutputRecord("", empty_grp),);
        }
        list<hash<auto>> rv = ();
        foreach string gkey in (group_order) {
            push rv, buildOutputRecord(gkey, groups{gkey});
        }
        return rv;
    }

    #! Returns current group count
    int getGroupCount() {
        return groups.size();
    }

    #! Returns current estimated bytes used
    int getUsedBytes() {
        return used_bytes;
    }

    private hash<auto!> initGroupAggs() {
        hash<auto!> agg = {};
        foreach hash<DataProviderQueryOutput> spec in (output_specs) {
            if (!exists spec.aggregate) {
                continue;
            }
            switch (spec.aggregate) {
                case DataProviderAggregate::Count:
                case DataProviderAggregate::CountDistinct:
                    break;
                case DataProviderAggregate::CountValues:
                    agg{spec.name} = {"count": 0};
                    break;
                case DataProviderAggregate::Sum:
                case DataProviderAggregate::Avg:
                    agg{spec.name} = {"count": 0, "has_float": False, "exact_sum": 0n, "float_sum": 0.0};
                    break;
                case DataProviderAggregate::Min:
                case DataProviderAggregate::Max:
                    agg{spec.name} = {"initialized": False, "val": NULL, "val_bytes": 0};
                    break;
            }
        }
        return agg;
    }

    #! Updates a group's accumulators for one record; returns incremental bytes added (enforcing max_bytes before storing)
    private int updateGroupAggs(string gkey, reference<hash<auto!>> grp, hash<auto> rec, int current_bytes) {
        int added_bytes = 0;
        hash<auto!> agg = grp.agg;

        # First evaluate all expressions, check types, and check memory budget before mutating any state
        list<hash<auto>> pending = ();
        foreach hash<DataProviderQueryOutput> spec in (output_specs) {
            if (!exists spec.aggregate || spec.aggregate == DataProviderAggregate::Count) {
                continue;
            }
            auto val = DataProviderQueryEvaluator::evalValue(rec, spec.expression);
            if (DataProviderQueryEvaluator::isNullOrMissing(val)) {
                continue;
            }
            if (spec.aggregate == DataProviderAggregate::CountDistinct) {
                string vkey = DataProviderQueryEvaluator::canonicalValueKey(val);
                if (!(distinct_seen{gkey}{spec.name}.hasKey(vkey) ?? False)) {
                    int inc = 48 + vkey.size();
                    if (exists max_bytes && current_bytes + added_bytes + inc > max_bytes) {
                        throw "QUERY-LIMIT-EXCEEDED",
                            sprintf("query exceeded max_bytes limit of %d", max_bytes),
                            {"limit": "max_bytes", "max": max_bytes, "side": "local",
                             "count": current_bytes + added_bytes + inc};
                    }
                    added_bytes += inc;
                    push pending, {"spec": spec, "vkey": vkey};
                }
            } else if (spec.aggregate == DataProviderAggregate::Sum || spec.aggregate == DataProviderAggregate::Avg) {
                int tc = val.typeCode();
                if (tc != NT_INT && tc != NT_FLOAT && tc != NT_NUMBER) {
                    throw "QUERY-TYPE-ERROR",
                        sprintf("aggregate %y requires a numeric value, got type %y", spec.aggregate, val.type());
                }
                push pending, {"spec": spec, "val": val, "tc": tc};
            } else if (spec.aggregate == DataProviderAggregate::Min || spec.aggregate == DataProviderAggregate::Max) {
                hash<auto> st = agg{spec.name};
                bool will_store = False;
                if (!st.initialized) {
                    will_store = True;
                } else {
                    *int c = DataProviderQueryEvaluator::compareValues(val, st.val);
                    if (!exists c) {
                        throw "QUERY-TYPE-ERROR",
                            sprintf("aggregate %y cannot compare values of type %y and %y",
                                spec.aggregate, val.type(), st.val.type());
                    }
                    will_store = (spec.aggregate == DataProviderAggregate::Min && c < 0)
                        || (spec.aggregate == DataProviderAggregate::Max && c > 0);
                }
                if (will_store) {
                    int new_b = DataProviderQueryEvaluator::estimateBytes(val);
                    int delta = new_b - st.val_bytes;
                    if (delta > 0 && exists max_bytes && current_bytes + added_bytes + delta > max_bytes) {
                        throw "QUERY-LIMIT-EXCEEDED",
                            sprintf("query exceeded max_bytes limit of %d", max_bytes),
                            {"limit": "max_bytes", "max": max_bytes, "side": "local",
                             "count": current_bytes + added_bytes + delta};
                    }
                    added_bytes += delta;
                    push pending, {"spec": spec, "val": val, "val_bytes": new_b};
                }
            } else {
                push pending, {"spec": spec, "val": val};
            }
        }

        ++grp.record_count;
        foreach hash<auto> item in (pending) {
            hash<DataProviderQueryOutput> spec = item.spec;
            if (spec.aggregate == DataProviderAggregate::CountDistinct) {
                # Mutate member hash directly in place so Qore COW never copies the set
                distinct_seen{gkey}{spec.name}{item.vkey} = True;
                continue;
            }
            auto val = item.val;
            hash<auto!> st = agg{spec.name};
            switch (spec.aggregate) {
                case DataProviderAggregate::Count:
                case DataProviderAggregate::CountDistinct:
                    break;
                case DataProviderAggregate::CountValues:
                    ++st.count;
                    break;
                case DataProviderAggregate::Sum:
                case DataProviderAggregate::Avg: {
                    int tc = item.tc;
                    ++st.count;
                    if (tc == NT_FLOAT) {
                        if (!st.has_float) {
                            st.float_sum = float(st.exact_sum);
                            st.has_float = True;
                        }
                        st.float_sum += val;
                    } else if (st.has_float) {
                        st.float_sum += float(val);
                    } else {
                        st.exact_sum += (tc == NT_NUMBER ? val : number(val));
                    }
                    break;
                }
                case DataProviderAggregate::Min:
                case DataProviderAggregate::Max: {
                    st.val = val;
                    st.val_bytes = item.val_bytes;
                    st.initialized = True;
                    break;
                }
            }
            agg{spec.name} = st;
        }
        grp.agg = agg;
        return added_bytes;
    }

    private hash<auto> buildOutputRecord(string gkey, hash<auto> grp) {
        hash<auto> out = {};
        foreach hash<DataProviderQueryOutput> spec in (output_specs) {
            if (!exists spec.aggregate) {
                if (spec.expression instanceof hash<DataProviderFieldReference>) {
                    string fname = cast<hash<DataProviderFieldReference>>(spec.expression).field;
                    out{spec.name} = grp.group_values.hasKey(fname) ? grp.group_values{fname} : NULL;
                } else {
                    auto v = DataProviderQueryEvaluator::evalValue(grp.group_values, spec.expression);
                    out{spec.name} = DataProviderQueryEvaluator::isNullOrMissing(v) ? NULL : v;
                }
                continue;
            }
            switch (spec.aggregate) {
                case DataProviderAggregate::Count:
                    out{spec.name} = grp.record_count;
                    break;
                case DataProviderAggregate::CountValues:
                    out{spec.name} = grp.agg{spec.name}.count;
                    break;
                case DataProviderAggregate::CountDistinct:
                    out{spec.name} = distinct_seen{gkey}{spec.name}.size();
                    break;
                case DataProviderAggregate::Sum: {
                    hash<auto> st = grp.agg{spec.name};
                    if (!st.count) {
                        out{spec.name} = NULL;
                    } else {
                        out{spec.name} = st.has_float ? st.float_sum : st.exact_sum;
                    }
                    break;
                }
                case DataProviderAggregate::Avg: {
                    hash<auto> st = grp.agg{spec.name};
                    if (!st.count) {
                        out{spec.name} = NULL;
                    } else if (st.has_float) {
                        out{spec.name} = st.float_sum / float(st.count);
                    } else {
                        out{spec.name} = DataProviderQueryEvaluator::exactAvgHalfUp(st.exact_sum, st.count);
                    }
                    break;
                }
                case DataProviderAggregate::Min:
                case DataProviderAggregate::Max: {
                    hash<auto> st = grp.agg{spec.name};
                    out{spec.name} = st.initialized ? st.val : NULL;
                    break;
                }
            }
        }
        return out;
    }
}

#! Validates and plans a @ref DataProviderQuery against a provider's declared @ref DataProviderQueryCapabilities
/** @since %DataProvider 3.77
*/
public class DataProviderQueryPlanner {
    #! Plans a query without reading any records from the provider
    static hash<DataProviderQueryPlan> plan(AbstractDataProvider provider, hash<DataProviderQuery> query,
            *hash<DataProviderQueryOptions> query_opts, *hash<auto> search_options) {
        hash<DataProviderQueryOptions> opts = query_opts ?? <DataProviderQueryOptions>{};
        list<hash<DataProviderQueryProblem>> problems = ();
        list<hash<DataProviderQueryStep>> steps = ();
        list<string> warnings = ();

        # 1. Validate query structure, limits, and conflicting search options
        validateQuery(query, opts, search_options, \problems);
        if (!problems && hasNestedFieldPath(query)) {
            if (*hash<string, AbstractDataField> fields = provider.getRecordType(search_options)) {
                validateQueryFieldPaths(query, fields, \problems);
            }
        }
        if (problems) {
            return <DataProviderQueryPlan>{
                "executable": False,
                "steps": steps,
                "problems": problems,
                "warnings": warnings ? warnings : NOTHING,
            };
        }

        # 2. Obtain provider capabilities (what is not declared is not trusted)
        hash<DataProviderQueryCapabilities> caps = provider.getQueryCapabilities(query, opts);

        # 3. Check completeness and request-count option BEFORE limit == 0 shortcut
        if (!caps.complete_results) {
            push problems, <DataProviderQueryProblem>{
                "code": "SOURCE-INCOMPLETE",
                "desc": "the provider does not declare complete results and cannot be trusted for query execution",
            };
        }
        if (exists opts.max_requests && !caps.supports_count_requests) {
            push problems, <DataProviderQueryProblem>{
                "code": "MAX-REQUESTS-UNSUPPORTED",
                "desc": "max_requests was specified, but the provider cannot count its requests",
            };
        }

        # 4. Special case: limit == 0 produces no records without reading the source (only if executable so far)
        if (exists query.limit && query.limit == 0) {
            push steps, <DataProviderQueryStep>{
                "location": "local",
                "kind": "limit",
                "detail": "limit 0 (no source read)",
            };
            return <DataProviderQueryPlan>{
                "executable": !problems,
                "steps": steps,
                "problems": problems ? problems : NOTHING,
                "warnings": warnings ? warnings : NOTHING,
                "execution_spec": !problems ? {
                    "limit_zero": True,
                } : NOTHING,
            };
        }

        # 5. Determine whether query has grouping/aggregates
        bool has_agg = False;
        if (query.output) {
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                if (exists o.aggregate) {
                    has_agg = True;
                    break;
                }
            }
        }
        bool is_grouped = boolean(query.group_by) || has_agg;

        # 6. Partition where_cond into pushdownable and residual conjuncts
        *hash<DataProviderExpression> source_where;
        *hash<DataProviderExpression> local_where;
        if (query.where_cond) {
            if (caps.supports_where && caps.supported_operators) {
                hash<auto> split = splitCondition(query.where_cond, caps, opts);
                source_where = split.pushed;
                local_where = split.residual;
            } else {
                local_where = query.where_cond;
            }
        }

        bool needs_local_work = False;
        bool has_local_text = False;

        if (source_where) {
            push steps, <DataProviderQueryStep>{
                "location": "source",
                "kind": "condition",
                "detail": "source filter pushdown",
            };
        }
        if (local_where) {
            needs_local_work = True;
            if (expressionUsesText(local_where)) {
                has_local_text = True;
            }
            push steps, <DataProviderQueryStep>{
                "location": "local",
                "kind": "condition",
                "detail": "local 3VL residual filter",
            };
        }

        # 7. Grouping and aggregates (blocked from pushdown if local_where exists)
        bool push_group = False;
        if (is_grouped) {
            if (!local_where && canPushGroup(query, caps, opts)) {
                push_group = True;
                push steps, <DataProviderQueryStep>{
                    "location": "source",
                    "kind": "group",
                    "detail": sprintf("source group (%d group key(s), %d output(s))",
                        query.group_by.size(), query.output.size()),
                };
            } else {
                needs_local_work = True;
                if (query.group_by || queryHasTextSensitiveAggregate(query)) {
                    has_local_text = True;
                }
                push steps, <DataProviderQueryStep>{
                    "location": "local",
                    "kind": "group",
                    "detail": sprintf("local group (%d group key(s), %d output(s))",
                        query.group_by.size(), query.output.size()),
                };
            }
        }

        # 8. Having
        bool push_having = False;
        if (query.having) {
            if (push_group && caps.supports_having && caps.supported_operators
                    && canPushExpression(query.having, caps, opts)) {
                push_having = True;
                push steps, <DataProviderQueryStep>{
                    "location": "source",
                    "kind": "having",
                    "detail": "source having filter",
                };
            } else {
                needs_local_work = True;
                if (expressionUsesText(query.having)) {
                    has_local_text = True;
                }
                push steps, <DataProviderQueryStep>{
                    "location": "local",
                    "kind": "having",
                    "detail": "local 3VL having filter",
                };
            }
        }

        # 9. Non-grouped output projection (naming and leaving out fields is always allowed locally;
        # when local_where exists, source must return all fields needed by local_where, so project locally)
        bool push_output = False;
        if (!is_grouped && query.output) {
            if (!local_where && caps.supports_output && allSimpleFieldOutputs(query.output)) {
                push_output = True;
                push steps, <DataProviderQueryStep>{
                    "location": "source",
                    "kind": "output",
                    "detail": sprintf("source projection (%d field(s))", query.output.size()),
                };
            } else {
                # Only naming/omitting fields is allowed without allow_local; computed expressions require allow_local
                if (!allSimpleFieldOutputs(query.output)) {
                    needs_local_work = True;
                    foreach hash<DataProviderQueryOutput> o in (query.output) {
                        if (o.expression instanceof hash<DataProviderExpression>
                                && expressionUsesText(cast<hash<DataProviderExpression>>(o.expression))) {
                            has_local_text = True;
                        }
                    }
                }
                push steps, <DataProviderQueryStep>{
                    "location": "local",
                    "kind": "output",
                    "detail": sprintf("local projection (%d field(s))", query.output.size()),
                };
            }
        }

        # 10. Order by (blocked from pushdown if local_where, local group, local having, or local output projection)
        bool push_order = False;
        if (query.order_by) {
            bool local_prev = boolean(local_where) || (is_grouped && !push_group) || (query.having && !push_having)
                || (!is_grouped && query.output && !push_output);
            if (!local_prev && canPushOrder(query.order_by, caps, opts)) {
                push_order = True;
                push steps, <DataProviderQueryStep>{
                    "location": "source",
                    "kind": "order",
                    "detail": sprintf("source order (%d key(s))", query.order_by.size()),
                };
            } else {
                needs_local_work = True;
                has_local_text = True;
                push steps, <DataProviderQueryStep>{
                    "location": "local",
                    "kind": "order",
                    "detail": sprintf("local nulls-last order (%d key(s))", query.order_by.size()),
                };
            }
        }

        # 11. Offset and Limit
        bool local_before_slice = boolean(local_where) || (is_grouped && !push_group)
            || (query.having && !push_having) || (query.order_by && !push_order);
        bool push_offset = False;
        bool push_limit = False;
        if (exists query.offset && query.offset > 0) {
            if (!local_before_slice && caps.supports_offset) {
                push_offset = True;
                push steps, <DataProviderQueryStep>{
                    "location": "source",
                    "kind": "offset",
                    "detail": sprintf("source offset %d", query.offset),
                };
            } else {
                needs_local_work = True;
                push steps, <DataProviderQueryStep>{
                    "location": "local",
                    "kind": "offset",
                    "detail": sprintf("local offset %d", query.offset),
                };
            }
        }
        if (exists query.limit) {
            if (!local_before_slice && (!exists query.offset || query.offset == 0 || push_offset)
                    && caps.supports_limit) {
                push_limit = True;
                push steps, <DataProviderQueryStep>{
                    "location": "source",
                    "kind": "limit",
                    "detail": sprintf("source limit %d", query.limit),
                };
            } else {
                needs_local_work = True;
                push steps, <DataProviderQueryStep>{
                    "location": "local",
                    "kind": "limit",
                    "detail": sprintf("local limit %d", query.limit),
                };
            }
        }

        # 12. Warnings for non-deterministic order with limit/offset
        if ((exists query.limit || (exists query.offset && query.offset > 0)) && !query.order_by) {
            push warnings, "query specifies limit or offset without order_by; result order may not be deterministic";
        }

        # 13. Local-work and text-rule gating (complete_results already checked in step 3)
        if (needs_local_work) {
            if (!opts.allow_local) {
                push problems, <DataProviderQueryProblem>{
                    "code": "LOCAL-WORK-NOT-ALLOWED",
                    "desc": "the source cannot execute all query clauses natively; set allow_local = True and "
                        "max_scan_records to allow local execution",
                };
            } else if (!exists opts.max_scan_records) {
                push problems, <DataProviderQueryProblem>{
                    "code": "MAX-SCAN-RECORDS-REQUIRED",
                    "desc": "max_scan_records is required when allow_local is True",
                };
            }
        }
        if (opts.source_text && has_local_text) {
            push problems, <DataProviderQueryProblem>{
                "code": "SOURCE-TEXT-LOCAL-CONFLICT",
                "desc": "source_text cannot be combined with local steps that compare, group, or order text",
            };
        }

        return <DataProviderQueryPlan>{
            "executable": !problems,
            "steps": steps,
            "problems": problems ? problems : NOTHING,
            "warnings": warnings ? warnings : NOTHING,
            "execution_spec": !problems ? {
                "limit_zero": False,
                "source_where": source_where,
                "local_where": local_where,
                "is_grouped": is_grouped,
                "push_group": push_group,
                "push_having": push_having,
                "push_output": push_output,
                "push_order": push_order,
                "push_offset": push_offset,
                "push_limit": push_limit,
                "query": query,
                "query_opts": opts,
                "search_options": search_options,
            } : NOTHING,
        };
    }

    #! Validates query structure, expression depth/size limits, and options
    static validateQuery(hash<DataProviderQuery> query, hash<DataProviderQueryOptions> opts,
            *hash<auto> search_options, reference<list<hash<DataProviderQueryProblem>>> problems,
            *hash<string, AbstractDataField> fields) {
        # Check conflicting search_options
        if (search_options) {
            foreach string k in (keys search_options) {
                if (DataProviderQueryConflictingSearchOptions{k}) {
                    push problems, <DataProviderQueryProblem>{
                        "code": "CONFLICTING-SEARCH-OPTION",
                        "desc": sprintf("search option %y conflicts with DataProviderQuery and must be specified in "
                            "the query object instead", k),
                    };
                }
            }
        }

        # Check negative query_opts limits
        if (exists opts.max_scan_records && opts.max_scan_records < 0) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY-OPTION",
                "desc": sprintf("max_scan_records must be >= 0, got %d", opts.max_scan_records),
            };
        }
        if (exists opts.max_groups && opts.max_groups < 0) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY-OPTION",
                "desc": sprintf("max_groups must be >= 0, got %d", opts.max_groups),
            };
        }
        if (exists opts.max_bytes && opts.max_bytes < 0) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY-OPTION",
                "desc": sprintf("max_bytes must be >= 0, got %d", opts.max_bytes),
            };
        }
        if (exists opts.max_requests && opts.max_requests < 0) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY-OPTION",
                "desc": sprintf("max_requests must be >= 0, got %d", opts.max_requests),
            };
        }
        if (exists opts.max_time && opts.max_time < 0) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY-OPTION",
                "desc": sprintf("max_time must be >= 0, got %y", opts.max_time),
            };
        }

        # Check limit and offset
        if (exists query.limit && query.limit < 0) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY",
                "desc": sprintf("limit must be >= 0, got %d", query.limit),
            };
        }
        if (exists query.offset && query.offset < 0) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY",
                "desc": sprintf("offset must be >= 0, got %d", query.offset),
            };
        }

        # Check empty lists when present
        if (exists query.output && !query.output) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY",
                "desc": "output list cannot be empty (omit output for all fields)",
            };
        }
        if (exists query.group_by && !query.group_by) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY",
                "desc": "group_by list cannot be empty",
            };
        }
        if (exists query.order_by && !query.order_by) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-QUERY",
                "desc": "order_by list cannot be empty",
            };
        }

        # Check expression nesting depth & total places across the entire query using DpqlParser limits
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
            *string level_err = DpqlParser::getLevelProblem(all_exprs);
            if (level_err) {
                push problems, <DataProviderQueryProblem>{
                    "code": "QUERY-LIMIT-ERROR",
                    "desc": level_err,
                };
            }
            # Validate all operators and argument counts before any planning or execution
            foreach auto expr in (all_exprs) {
                if (expr instanceof hash<DataProviderExpression>) {
                    validateExpressionOperators(cast<hash<DataProviderExpression>>(expr), \problems);
                }
            }
        }

        # Validate group_by field names
        hash<string, bool> group_fields;
        if (query.group_by) {
            foreach hash<DataProviderFieldReference> gf in (query.group_by) {
                if (!gf.field.val()) {
                    push problems, <DataProviderQueryProblem>{
                        "code": "INVALID-QUERY",
                        "desc": "group_by field name cannot be empty",
                    };
                } else {
                    group_fields{gf.field} = True;
                }
            }
        }

        # Validate output items
        hash<string, bool> output_names;
        hash<string, bool> having_allowed_names;
        bool has_agg = False;
        if (query.output) {
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                if (!o.name.val()) {
                    push problems, <DataProviderQueryProblem>{
                        "code": "INVALID-QUERY",
                        "desc": "output field name cannot be empty",
                    };
                    continue;
                }
                if (output_names{o.name}) {
                    push problems, <DataProviderQueryProblem>{
                        "code": "INVALID-QUERY",
                        "desc": sprintf("duplicate output field name %y", o.name),
                    };
                    continue;
                }
                output_names{o.name} = True;

                if (exists o.aggregate) {
                    has_agg = True;
                    having_allowed_names{o.name} = True;
                    if (o.aggregate == DataProviderAggregate::Count) {
                        if (exists o.expression) {
                            push problems, <DataProviderQueryProblem>{
                                "code": "INVALID-QUERY",
                                "desc": sprintf("output %y: Count aggregate must not specify an expression", o.name),
                            };
                        }
                    } else if (!exists o.expression) {
                        push problems, <DataProviderQueryProblem>{
                            "code": "INVALID-QUERY",
                            "desc": sprintf("output %y: aggregate %y requires an expression", o.name, o.aggregate),
                        };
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
                push problems, <DataProviderQueryProblem>{
                    "code": "INVALID-QUERY",
                    "desc": "output must be specified when group_by or aggregates are used",
                };
            } else {
                foreach hash<DataProviderQueryOutput> o in (query.output) {
                    if (exists o.aggregate) {
                        continue;
                    }
                    if (!(o.expression instanceof hash<DataProviderFieldReference>)
                            || !group_fields{cast<hash<DataProviderFieldReference>>(o.expression).field}) {
                        push problems, <DataProviderQueryProblem>{
                            "code": "INVALID-QUERY",
                            "desc": sprintf("output %y is neither an aggregate nor a group_by field", o.name),
                        };
                    }
                }
            }
        }

        # Validate having
        if (query.having) {
            if (!is_grouped) {
                push problems, <DataProviderQueryProblem>{
                    "code": "INVALID-QUERY",
                    "desc": "having requires group_by or at least one aggregate in output",
                };
            } else {
                list<string> refs = collectFieldRefs(query.having);
                foreach string r in (refs) {
                    if (!isHavingName(r, having_allowed_names)) {
                        push problems, <DataProviderQueryProblem>{
                            "code": "INVALID-QUERY",
                            "desc": sprintf("having references %y which is not a group key or aggregate output name", r),
                        };
                    }
                }
            }
        }

        # Validate order_by
        if (query.order_by) {
            foreach hash<DataProviderQueryOrder> ord in (query.order_by) {
                if (!ord.name.val()) {
                    push problems, <DataProviderQueryProblem>{
                        "code": "INVALID-QUERY",
                        "desc": "order_by field name cannot be empty",
                    };
                } else if (query.output && !output_names{ord.name}) {
                    push problems, <DataProviderQueryProblem>{
                        "code": "INVALID-QUERY",
                        "desc": sprintf("order_by references %y which is not an output field name", ord.name),
                    };
                }
            }
        }

        # Validate field paths against known closed record types when supplied
        if (fields && !problems) {
            validateQueryFieldPaths(query, fields, \problems);
        }
    }

    #! Returns @ref True if any field path in the query has more than one segment
    private static bool hasNestedFieldPath(hash<DataProviderQuery> query) {
        if (query.where_cond && exprHasNestedFieldPath(query.where_cond)) {
            return True;
        }
        if (query.group_by) {
            foreach hash<DataProviderFieldReference> gf in (query.group_by) {
                if (gf.field.val() && (gf.field_path ?? AbstractDataProvider::getFieldPath(gf.field)).size() > 1) {
                    return True;
                }
            }
        }
        if (query.output) {
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                if (o.expression instanceof hash<DataProviderFieldReference>) {
                    hash<DataProviderFieldReference> ref = cast<hash<DataProviderFieldReference>>(o.expression);
                    if (ref.field.val()
                            && (ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field)).size() > 1) {
                        return True;
                    }
                } else if (o.expression instanceof hash<DataProviderExpression>
                        && exprHasNestedFieldPath(cast<hash<DataProviderExpression>>(o.expression))) {
                    return True;
                }
            }
        } else if (query.order_by) {
            foreach hash<DataProviderQueryOrder> ord in (query.order_by) {
                if (ord.name.val() && AbstractDataProvider::getFieldPath(ord.name).size() > 1) {
                    return True;
                }
            }
        }
        return False;
    }

    #! Returns @ref True if an expression contains any non-item-scoped field path with more than one segment
    private static bool exprHasNestedFieldPath(hash<DataProviderExpression> exp) {
        if (exp.exp == DP_OP_EXISTS) {
            return False;
        }
        foreach auto arg in (exp.args) {
            if (DpqlParser::isItemScopedArg(exp, $#)) {
                continue;
            }
            if (arg instanceof hash<DataProviderFieldReference>) {
                hash<DataProviderFieldReference> ref = cast<hash<DataProviderFieldReference>>(arg);
                if (ref.field.val()
                        && (ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field)).size() > 1) {
                    return True;
                }
            } else if (arg instanceof hash<DataProviderExpression>
                    && exprHasNestedFieldPath(cast<hash<DataProviderExpression>>(arg))) {
                return True;
            }
        }
        return False;
    }

    #! Validates field reference paths in a query against the provider's record type
    private static validateQueryFieldPaths(hash<DataProviderQuery> query, hash<string, AbstractDataField> fields,
            reference<list<hash<DataProviderQueryProblem>>> problems) {
        if (query.where_cond) {
            validateExprFieldPaths(query.where_cond, fields, \problems);
        }
        if (query.group_by) {
            foreach hash<DataProviderFieldReference> gf in (query.group_by) {
                if (gf.field.val()) {
                    if (*string err = AbstractDataProvider::getFieldReferencePathProblem(gf, fields)) {
                        push problems, <DataProviderQueryProblem>{
                            "code": "INVALID-QUERY",
                            "desc": err,
                        };
                    }
                }
            }
        }
        if (query.output) {
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                if (o.expression instanceof hash<DataProviderFieldReference>) {
                    if (*string err = AbstractDataProvider::getFieldReferencePathProblem(
                            cast<hash<DataProviderFieldReference>>(o.expression), fields)) {
                        push problems, <DataProviderQueryProblem>{
                            "code": "INVALID-QUERY",
                            "desc": err,
                        };
                    }
                } else if (o.expression instanceof hash<DataProviderExpression>) {
                    validateExprFieldPaths(cast<hash<DataProviderExpression>>(o.expression), fields, \problems);
                }
            }
        } else if (query.order_by) {
            foreach hash<DataProviderQueryOrder> ord in (query.order_by) {
                if (ord.name.val()) {
                    if (*string err = AbstractDataProvider::getFieldReferencePathProblem(
                            <DataProviderFieldReference>{"field": ord.name}, fields)) {
                        push problems, <DataProviderQueryProblem>{
                            "code": "INVALID-QUERY",
                            "desc": err,
                        };
                    }
                }
            }
        }
    }

    #! Recursively validates field reference paths inside an expression against known record fields
    private static validateExprFieldPaths(hash<DataProviderExpression> exp, hash<string, AbstractDataField> fields,
            reference<list<hash<DataProviderQueryProblem>>> problems) {
        if (exp.exp == DP_OP_EXISTS) {
            return;
        }
        foreach auto arg in (exp.args) {
            if (DpqlParser::isItemScopedArg(exp, $#)) {
                continue;
            }
            if (arg instanceof hash<DataProviderFieldReference>) {
                if (*string err = AbstractDataProvider::getFieldReferencePathProblem(
                        cast<hash<DataProviderFieldReference>>(arg), fields)) {
                    push problems, <DataProviderQueryProblem>{
                        "code": "INVALID-QUERY",
                        "desc": err,
                    };
                }
            } else if (arg instanceof hash<DataProviderExpression>) {
                validateExprFieldPaths(cast<hash<DataProviderExpression>>(arg), fields, \problems);
            }
        }
    }

    #! Splits a condition into pushdownable and residual conjuncts based on provider capabilities
    private static hash<auto> splitCondition(hash<DataProviderExpression> cond,
            hash<DataProviderQueryCapabilities> caps, hash<DataProviderQueryOptions> opts) {
        if (cond.exp == DP_OP_AND) {
            list<hash<DataProviderExpression>> pushed = ();
            list<hash<DataProviderExpression>> residual = ();
            foreach auto arg in (cond.args) {
                if (arg instanceof hash<DataProviderExpression>) {
                    hash<DataProviderExpression> sub_exp = cast<hash<DataProviderExpression>>(arg);
                    if (canPushExpression(sub_exp, caps, opts)) {
                        push pushed, sub_exp;
                    } else {
                        push residual, sub_exp;
                    }
                } else {
                    push residual, cond;
                    return {"pushed": NOTHING, "residual": cond};
                }
            }
            *hash<DataProviderExpression> p_exp;
            if (pushed.size() == 1) {
                p_exp = pushed[0];
            } else if (pushed.size() > 1) {
                p_exp = <DataProviderExpression>{"exp": DP_OP_AND, "args": pushed};
            }
            *hash<DataProviderExpression> r_exp;
            if (residual.size() == 1) {
                r_exp = residual[0];
            } else if (residual.size() > 1) {
                r_exp = <DataProviderExpression>{"exp": DP_OP_AND, "args": residual};
            }
            return {"pushed": p_exp, "residual": r_exp};
        }
        if (canPushExpression(cond, caps, opts)) {
            return {"pushed": cond, "residual": NOTHING};
        }
        return {"pushed": NOTHING, "residual": cond};
    }

    #! Returns @ref True if an expression tree can be pushed down with exact query semantics
    private static bool canPushExpression(hash<DataProviderExpression> exp,
            hash<DataProviderQueryCapabilities> caps, hash<DataProviderQueryOptions> opts) {
        if (!caps.supported_operators{exp.exp}) {
            return False;
        }
        if (exp.exp == DP_SEARCH_OP_IN && exists caps.max_in_list) {
            int n = exp.args.size() == 2 && exp.args[1].typeCode() == NT_LIST
                ? exp.args[1].size()
                : (exp.args.size() - 1);
            if (n > caps.max_in_list) {
                return False;
            }
        }
        # Text comparisons require exact text capability unless source_text is enabled
        if (!caps.supports_exact_text && !opts.source_text && expressionUsesText(exp)) {
            return False;
        }
        foreach auto arg in (exp.args) {
            if (arg instanceof hash<DataProviderExpression>) {
                if (!canPushExpression(cast<hash<DataProviderExpression>>(arg), caps, opts)) {
                    return False;
                }
            }
        }
        return True;
    }

    private static bool canPushGroup(hash<DataProviderQuery> query, hash<DataProviderQueryCapabilities> caps,
            hash<DataProviderQueryOptions> opts) {
        if (!caps.supports_group_by || !caps.supported_aggregates) {
            return False;
        }
        if ((query.group_by || queryHasTextSensitiveAggregate(query))
                && !caps.supports_exact_text && !opts.source_text) {
            return False;
        }
        foreach hash<DataProviderQueryOutput> o in (query.output) {
            if (exists o.aggregate) {
                if (!caps.supported_aggregates{string(o.aggregate)}) {
                    return False;
                }
                if ((o.aggregate == DataProviderAggregate::Sum || o.aggregate == DataProviderAggregate::Avg)
                        && !caps.supports_exact_decimal_sum) {
                    return False;
                }
                if (o.expression instanceof hash<DataProviderExpression>
                        && !canPushExpression(cast<hash<DataProviderExpression>>(o.expression), caps, opts)) {
                    return False;
                }
            }
        }
        return True;
    }

    private static bool queryHasTextSensitiveAggregate(hash<DataProviderQuery> query) {
        if (!query.output) {
            return False;
        }
        foreach hash<DataProviderQueryOutput> o in (query.output) {
            if (o.aggregate == DataProviderAggregate::Min
                    || o.aggregate == DataProviderAggregate::Max
                    || o.aggregate == DataProviderAggregate::CountDistinct) {
                return True;
            }
        }
        return False;
    }

    private static validateExpressionOperators(hash<DataProviderExpression> exp,
            reference<list<hash<DataProviderQueryProblem>>> problems) {
        *hash<auto> spec = DataProviderQueryEvaluator::SupportedLocalOperators{exp.exp};
        if (!spec) {
            push problems, <DataProviderQueryProblem>{
                "code": "UNSUPPORTED-OPERATOR",
                "desc": sprintf("operator %y is not supported in DataProviderQuery", exp.exp),
            };
            return;
        }
        int nargs = exp.args.size();
        if (nargs < spec.min || (spec.max >= 0 && nargs > spec.max)) {
            push problems, <DataProviderQueryProblem>{
                "code": "INVALID-ARITY",
                "desc": sprintf("operator %y expects %s argument(s), got %d", exp.exp,
                    spec.max < 0 ? sprintf("at least %d", spec.min)
                        : (spec.min == spec.max ? string(spec.min) : sprintf("%d..%d", spec.min, spec.max)),
                    nargs),
            };
            return;
        }
        foreach auto arg in (exp.args) {
            if (arg instanceof hash<DataProviderExpression>) {
                validateExpressionOperators(cast<hash<DataProviderExpression>>(arg), \problems);
            }
        }
    }

    private static bool canPushOrder(list<hash<DataProviderQueryOrder>> order_by,
            hash<DataProviderQueryCapabilities> caps, hash<DataProviderQueryOptions> opts) {
        if (!caps.supports_order_by || !caps.supports_nulls_last) {
            return False;
        }
        if (!caps.supports_exact_text && !opts.source_text) {
            return False;
        }
        if (order_by.size() > 1 && !caps.supports_mixed_order_direction) {
            bool first_desc = order_by[0].desc;
            foreach hash<DataProviderQueryOrder> o in (order_by) {
                if (o.desc != first_desc) {
                    return False;
                }
            }
        }
        return True;
    }

    private static bool allSimpleFieldOutputs(list<hash<DataProviderQueryOutput>> outputs) {
        foreach hash<DataProviderQueryOutput> o in (outputs) {
            if (exists o.aggregate || !(o.expression instanceof hash<DataProviderFieldReference>)) {
                return False;
            }
        }
        return True;
    }

    private static bool expressionUsesText(hash<DataProviderExpression> exp) {
        string op = exp.exp;
        if (op == DP_OP_REGEX_MATCH || op == DP_OP_REGEX_NMATCH || op == "like" || op == "ilike"
                || op == DP_OP_STARTS_WITH || op == "ends-with" || op == "contains") {
            return True;
        }
        # For comparisons (==, !=, <, <=, >, >=, in, between): if no non-string literal constrains the type
        # (e.g. field-to-field @a == @b), treat conservatively as potentially comparing text
        if (op == DP_SEARCH_OP_EQ || op == DP_SEARCH_OP_NE || op == DP_SEARCH_OP_LT || op == DP_SEARCH_OP_LE
                || op == DP_SEARCH_OP_GT || op == DP_SEARCH_OP_GE || op == DP_SEARCH_OP_BETWEEN
                || op == DP_SEARCH_OP_IN) {
            bool has_non_string_literal = False;
            foreach auto arg in (exp.args) {
                if (arg.typeCode() == NT_STRING) {
                    return True;
                }
                if (arg.typeCode() == NT_LIST) {
                    foreach auto elem in (arg) {
                        if (elem.typeCode() == NT_STRING) {
                            return True;
                        }
                        if (elem.typeCode() == NT_INT || elem.typeCode() == NT_FLOAT || elem.typeCode() == NT_NUMBER
                                || elem.typeCode() == NT_BOOLEAN || elem.typeCode() == NT_DATE) {
                            has_non_string_literal = True;
                        }
                    }
                } else if (arg.typeCode() == NT_INT || arg.typeCode() == NT_FLOAT || arg.typeCode() == NT_NUMBER
                        || arg.typeCode() == NT_BOOLEAN || arg.typeCode() == NT_DATE || arg.typeCode() == NT_NULL) {
                    has_non_string_literal = True;
                }
            }
            if (!has_non_string_literal) {
                return True;
            }
        }
        foreach auto arg in (exp.args) {
            if (arg.typeCode() == NT_STRING) {
                return True;
            }
            if (arg.typeCode() == NT_LIST) {
                foreach auto elem in (arg) {
                    if (elem.typeCode() == NT_STRING) {
                        return True;
                    }
                }
            }
            if (arg instanceof hash<DataProviderExpression>) {
                if (expressionUsesText(cast<hash<DataProviderExpression>>(arg))) {
                    return True;
                }
            }
        }
        return False;
    }

    #! A grouped record has flat output names, even when a name contains an escaped dot.
    static bool isHavingName(string field, hash<string, bool> names) {
        list<string> path = AbstractDataProvider::getFieldPath(field);
        return path.size() == 1 && names.hasKey(path[0]);
    }

    private static list<string> collectFieldRefs(hash<DataProviderExpression> exp) {
        list<string> rv = ();
        foreach auto arg in (exp.args) {
            if (arg instanceof hash<DataProviderFieldReference>) {
                push rv, cast<hash<DataProviderFieldReference>>(arg).field;
            } else if (arg instanceof hash<DataProviderExpression>) {
                rv += collectFieldRefs(cast<hash<DataProviderExpression>>(arg));
            }
        }
        return rv;
    }
}

#! Record iterator executing a @ref DataProviderQueryPlan locally over a source iterator
/** Enforces @c max_scan_records, @c max_groups, @c max_bytes, @c max_time, and cooperative cancellation
    before holding records in memory.

    @since %DataProvider 3.77
*/
public class DataProviderQueryRecordIterator inherits AbstractDataProviderRecordIterator {
    private {
        *AbstractDataProviderRecordIterator source;
        hash<auto> spec;
        hash<DataProviderQuery> query;
        hash<DataProviderQueryOptions> opts;
        *int deadline_us;
        int scanned = 0;
        int skipped = 0;
        int yielded = 0;
        bool materialized = False;
        bool streaming = False;
        *list<hash<auto>> rows;
        int pos = -1;
        *hash<auto> current_row;
        bool finished = False;
    }

    #! Creates a query record iterator from an executable plan's execution spec
    constructor(*AbstractDataProviderRecordIterator source, hash<auto> spec) {
        self.source = source;
        self.spec = spec;
        if (spec.limit_zero) {
            finished = True;
            return;
        }
        self.query = spec.query;
        self.opts = spec.query_opts;
        if (exists opts.max_time) {
            deadline_us = clock_get_monotonic_us() + int(opts.max_time) * 1000;
        }
        # Streaming mode is possible when there is no local grouping and no local ordering
        bool local_group = spec.is_grouped && !spec.push_group;
        bool local_order = boolean(query.order_by) && !spec.push_order;
        streaming = !local_group && !local_order;
    }

    bool valid() {
        if (finished) {
            return False;
        }
        if (streaming) {
            return exists current_row;
        }
        return materialized && pos >= 0 && pos < rows.size();
    }

    /** @throw INVALID-ITERATOR the iterator does not point to an element
    */
    hash<auto> getValue() {
        if (!valid()) {
            throw "INVALID-ITERATOR", "iterator is not pointing at a valid element";
        }
        return streaming ? current_row : rows[pos];
    }

    *hash<string, AbstractDataField> getRecordType() {
        return NOTHING;
    }

    private bool nextImpl() {
        if (finished) {
            return False;
        }
        checkTimeLimit();
        if (streaming) {
            return nextStreaming();
        }
        if (!materialized) {
            materialize();
        }
        ++pos;
        if (pos >= rows.size()) {
            finished = True;
            return False;
        }
        return True;
    }

    private checkTimeLimit() {
        if (exists deadline_us && clock_get_monotonic_us() > deadline_us) {
            finished = True;
            remove current_row;
            remove source;
            throw "QUERY-LIMIT-EXCEEDED",
                sprintf("query exceeded max_time limit of %y", opts.max_time),
                {"limit": "max_time", "max": opts.max_time, "side": "local", "count": scanned};
        }
    }

    private checkScanLimit() {
        ++scanned;
        if (exists opts.max_scan_records && scanned > opts.max_scan_records) {
            finished = True;
            remove current_row;
            remove source;
            throw "QUERY-LIMIT-EXCEEDED",
                sprintf("query exceeded max_scan_records limit of %d", opts.max_scan_records),
                {"limit": "max_scan_records", "max": opts.max_scan_records, "side": "local", "count": scanned};
        }
    }

    private bool nextStreaming() {
        bool local_limit = exists query.limit && !spec.push_limit;
        bool local_offset = exists query.offset && query.offset > 0 && !spec.push_offset;
        if (local_limit && yielded >= query.limit) {
            finished = True;
            remove current_row;
            remove source;
            return False;
        }
        bool needs_scan_limit = spec.local_where || local_limit || local_offset || (query.output && !spec.push_output);
        if (needs_scan_limit && exists opts.max_scan_records && opts.max_scan_records == 0) {
            if (source && source.next()) {
                finished = True;
                remove current_row;
                remove source;
                throw "QUERY-LIMIT-EXCEEDED",
                    "query exceeded max_scan_records limit of 0",
                    {"limit": "max_scan_records", "max": 0, "side": "local", "count": 1};
            }
            finished = True;
            remove current_row;
            remove source;
            return False;
        }
        while (source && source.next()) {
            checkTimeLimit();
            if (needs_scan_limit) {
                checkScanLimit();
            }
            hash<auto> rec = source.getValue();
            if (spec.local_where) {
                if (DataProviderQueryEvaluator::evalCondition(rec, spec.local_where) !== True) {
                    continue;
                }
            }
            if (local_offset && skipped < query.offset) {
                ++skipped;
                continue;
            }
            current_row = projectRecord(rec);
            ++yielded;
            return True;
        }
        finished = True;
        remove current_row;
        remove source;
        return False;
    }

    private materialize() {
        materialized = True;
        bool local_group = spec.is_grouped && !spec.push_group;
        list<hash<auto>> buf = ();

        if (local_group) {
            DataProviderQueryAccumulator acc(query.output, query.group_by, opts.max_groups, opts.max_bytes);
            while (source && source.next()) {
                checkTimeLimit();
                checkScanLimit();
                hash<auto> rec = source.getValue();
                if (spec.local_where) {
                    if (DataProviderQueryEvaluator::evalCondition(rec, spec.local_where) !== True) {
                        continue;
                    }
                }
                acc.addRecord(rec);
            }
            remove source;
            buf = acc.finish();
            if (query.having && !spec.push_having) {
                list<hash<auto>> filtered = ();
                foreach hash<auto> r in (buf) {
                    checkTimeLimit();
                    if (DataProviderQueryEvaluator::evalCondition(r, query.having) === True) {
                        push filtered, r;
                    }
                }
                buf = filtered;
            }
        } else {
            int buf_bytes = 0;
            while (source && source.next()) {
                checkTimeLimit();
                checkScanLimit();
                hash<auto> rec = source.getValue();
                if (spec.local_where) {
                    if (DataProviderQueryEvaluator::evalCondition(rec, spec.local_where) !== True) {
                        continue;
                    }
                }
                hash<auto> out = projectRecord(rec);
                if (exists opts.max_bytes) {
                    int rbytes = DataProviderQueryEvaluator::estimateBytes(out);
                    if (buf_bytes + rbytes > opts.max_bytes) {
                        remove source;
                        throw "QUERY-LIMIT-EXCEEDED",
                            sprintf("query exceeded max_bytes limit of %d", opts.max_bytes),
                            {"limit": "max_bytes", "max": opts.max_bytes, "side": "local",
                             "count": buf_bytes + rbytes};
                    }
                    buf_bytes += rbytes;
                }
                push buf, out;
            }
            remove source;
        }

        # Apply local nulls-last ordering
        if (query.order_by && !spec.push_order && buf.size() > 1) {
            list<hash<DataProviderQueryOrder>> ob = query.order_by;
            buf = sort(buf, int sub (hash<auto> a, hash<auto> b) {
                checkTimeLimit();
                foreach hash<DataProviderQueryOrder> o in (ob) {
                    int c = DataProviderQueryEvaluator::compareForSort(a{o.name}, b{o.name}, o.desc);
                    if (c != 0) {
                        return c;
                    }
                }
                return 0;
            });
        }

        # Apply local offset and limit
        int start = (exists query.offset && query.offset > 0 && !spec.push_offset) ? query.offset : 0;
        if (start >= buf.size()) {
            rows = ();
            return;
        }
        int end = buf.size();
        if (exists query.limit && !spec.push_limit) {
            if (query.limit < end - start) {
                end = start + query.limit;
            }
        }
        if (end <= start) {
            rows = ();
            return;
        }
        rows = start == 0 && end == buf.size() ? buf : buf[start .. end - 1];
    }

    private hash<auto> projectRecord(hash<auto> rec) {
        if (!query.output || spec.push_output || spec.push_group) {
            return rec;
        }
        hash<auto> out = {};
        foreach hash<DataProviderQueryOutput> o in (query.output) {
            auto v = DataProviderQueryEvaluator::evalValue(rec, o.expression);
            out{o.name} = DataProviderQueryEvaluator::isNullOrMissing(v) ? NULL : v;
        }
        return out;
    }
}

}
