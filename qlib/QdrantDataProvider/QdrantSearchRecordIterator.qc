# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QdrantSearchRecordIterator class definition

/* QdrantSearchRecordIterator.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the QdrantDataProvider module
public namespace QdrantDataProvider {
#! Record iterator wrapping Qdrant query results
/** Calls <tt>POST /collections/{name}/points/query</tt> and iterates over scored point results
*/
public class QdrantSearchRecordIterator inherits DataProvider::AbstractDataProviderRecordIterator<hash<auto>> {
    private:internal {
        #! Record type
        const RecordType = new QdrantScoredPointRecordType();

        #! The underlying list iterator
        Qore::ListHashIterator i;
    }

    #! Creates the iterator
    /** @param rest the REST client connection
        @param collection_name the name of the collection to query
        @param where_cond the where clause mapped to Qdrant filter; supports both DataProvider expression trees
        (with \c exp key) and plain hash equality conditions; the field of an expression and each key of a plain hash
        is a field path, written in the payload key syntax of Qdrant (see
        @ref QdrantDataProvider::QdrantPayloadKey "QdrantPayloadKey"): \c order.id is the key \c id of the object
        \c order, and <tt>Unit\\.Price</tt> the key \c Unit.Price
        @param search_options search options; assumed to have already been processed for validity

        @throw WHERE-ERROR a field path has a key with a double quote or a backslash, which a Qdrant filter cannot name
    */
    constructor(RestClientIo::RestClientIo rest, string collection_name, *hash<auto> where_cond,
            *hash<auto> search_options)
            : AbstractDataProviderRecordIterator(search_options.requires_result) {
        # build request body from search options
        hash<auto> body;
        if (search_options.query) {
            body.query = search_options.query;
        }
        if (search_options."using") {
            body."using" = search_options."using";
        }
        if (search_options.filter) {
            body.filter = search_options.filter;
        }
        if (exists search_options.score_threshold) {
            body.score_threshold = search_options.score_threshold;
        }
        if (search_options.prefetch) {
            body.prefetch = search_options.prefetch;
        }
        if (search_options.params) {
            body.params = search_options.params;
        }
        if (exists search_options.limit) {
            body.limit = search_options.limit;
        }
        if (exists search_options.offset) {
            body.offset = search_options.offset;
        }
        if (exists search_options.with_payload) {
            body.with_payload = boolean(search_options.with_payload);
        } else {
            body.with_payload = True;
        }
        if (exists search_options.with_vector) {
            body.with_vector = boolean(search_options.with_vector);
        }
        if (search_options.lookup_from) {
            body.lookup_from = search_options.lookup_from;
        }

        # Process where_cond into a Qdrant filter
        if (where_cond) {
            *hash<auto> where_filter = processWhereCondition(where_cond);
            if (where_filter) {
                # Ensure the filter is a valid top-level Qdrant filter (must/should/must_not)
                where_filter = ensureTopLevelFilter(where_filter);
                if (body.filter) {
                    # Merge where_cond filter with search_options filter using AND semantics
                    body.filter = {"must": (where_filter, body.filter)};
                } else {
                    body.filter = where_filter;
                }
            }
        }

        string uri = sprintf("/collections/%s/points/query", encode_url(collection_name, True));
        *list<auto> points = rest.restPost(uri, body).body.result.points;
        i = new ListHashIterator(points);
    }

    #! Processes a DataProvider expression argument and returns the Qdrant filter hash
    /** @param exp the expression to process
        @param negate negate this predicate, keeping comparisons with missing fields unknown
        @return the Qdrant filter hash for the expression
    */
    hash<auto> processExpressionArg(hash<DataProviderExpression> exp, bool negate = False) {
        *hash<auto> expinfo = QdrantExpressions{exp.exp};
        if (!expinfo) {
            throw "WHERE-ERROR", sprintf("expression references unknown operator %y; known operators: %y",
                exp.exp, keys QdrantExpressions);
        }

        # Push NOT down to the comparisons. Negating a whole filter would also select missing fields.
        if (exp.exp == DP_OP_AND || exp.exp == DP_OP_OR || exp.exp == DP_SEARCH_OP_NOT) {
            if (!exp.args) {
                throw "WHERE-ERROR", sprintf("expression %y requires a non-empty argument list", exp.exp);
            }
            return call_function_args(expinfo.impl, (self, exp.args, negate));
        }

        # For comparison operators, first argument must be a field reference
        if (exp.args.size() < 1 || !(exp.args[0] instanceof hash<DataProviderFieldReference>)) {
            throw "WHERE-ERROR", sprintf("the first argument to expression %y must be a field reference",
                exp.exp);
        }
        hash<DataProviderFieldReference> field_ref = cast<hash<DataProviderFieldReference>>(exp.args[0]);
        # the field is a field path, written with the payload key syntax of Qdrant: a key with a dot, or another
        # character that the syntax uses, is quoted
        string field = QdrantSearchRecordIterator::getPayloadKey(field_ref.field, field_ref.field_path);

        string op = exp.exp;
        if ((op == DP_SEARCH_OP_EQ || op == DP_SEARCH_OP_NE) && exp.args.size() == 2
                && (!exists exp.args[1] || exp.args[1] === NULL)) {
            op = op == DP_SEARCH_OP_EQ ? DP_OP_IS_NULL : DP_OP_IS_NOT_NULL;
        }
        if (op == DP_OP_IS_NULL || op == DP_OP_IS_NOT_NULL) {
            if (negate) {
                op = op == DP_OP_IS_NULL ? DP_OP_IS_NOT_NULL : DP_OP_IS_NULL;
            }
            return call_function_args(QdrantExpressions{op}.impl, (field,));
        }
        if (negate && (op == DP_SEARCH_OP_EQ || op == DP_SEARCH_OP_NE)) {
            expinfo = QdrantExpressions{op == DP_SEARCH_OP_EQ ? DP_SEARCH_OP_NE : DP_SEARCH_OP_EQ};
            negate = False;
        }
        hash<auto> filter = comparison(exp, field, expinfo.impl);
        return negate ? {"must_not": ({"is_empty": {"key": field}}, filter)} : filter;
    }

    private hash<auto> comparison(hash<DataProviderExpression> exp, string field, code impl) {
        # For IN operator, collect all values into a single list
        if (exp.exp == DP_SEARCH_OP_IN) {
            list<auto> values = ();
            for (int j = 1; j < exp.args.size(); ++j) {
                if (exp.args[j].typeCode() == NT_LIST) {
                    values += exp.args[j];
                } else {
                    push values, exp.args[j];
                }
            }
            foreach auto value in (values) {
                checkOperand(exp.exp, value);
            }
            return call_function_args(impl, (field, values));
        }

        # For BETWEEN, pass field + lo + hi
        if (exp.exp == DP_SEARCH_OP_BETWEEN) {
            if (exp.args.size() < 3) {
                throw "WHERE-ERROR", sprintf("expression %y requires 3 arguments (field reference + lo + hi), "
                    "but got %d", exp.exp, exp.args.size());
            }
            checkOperand(exp.exp, exp.args[1]);
            checkOperand(exp.exp, exp.args[2]);
            return call_function_args(impl, (field, exp.args[1], exp.args[2]));
        }

        # Standard comparison operators: field + value
        if (exp.args.size() < 2) {
            throw "WHERE-ERROR", sprintf("expression %y requires at least 2 arguments (field reference + value), "
                "but got %d", exp.exp, exp.args.size());
        }
        checkOperand(exp.exp, exp.args[1]);
        return call_function_args(impl, (field, exp.args[1]));
    }

    private checkOperand(string op, auto value) {
        if (!exists value || value === NULL) {
            throw "WHERE-ERROR", sprintf("Qdrant operator %y does not accept a missing argument", op);
        }
    }

    #! Returns the Qdrant payload key path for a field path
    /** @param field the field path: keys separated by dots, with a dot in a key escaped with a backslash
        @param field_path the keys of \a field, if they are known

        @return the payload key path; see @ref QdrantDataProvider::QdrantPayloadKey "QdrantPayloadKey"

        @throw WHERE-ERROR a key has a double quote or a backslash, which a Qdrant filter cannot name
    */
    static string getPayloadKey(string field, *list<string> field_path) {
        *string key = QdrantPayloadKey::getPath(field_path ?? AbstractDataProvider::getFieldPath(field));
        if (!exists key) {
            throw "WHERE-ERROR", sprintf("the field \"%s\" has a key with a double quote or a backslash, which a "
                "Qdrant filter cannot name", field);
        }
        return key;
    }

    #! Returns @ref True if the iterator is valid
    bool valid() {
        return i.valid();
    }

    #! Returns a single record if the iterator is valid
    /** @throw INVALID-ITERATOR the iterator is not pointing at a valid element
    */
    hash<auto> getValue() {
        return i.getValue();
    }

    #! Returns the record description, if available
    *hash<string, DataProvider::AbstractDataField> getRecordType() {
        return RecordType.getFields();
    }

    #! Increments the row pointer
    private bool nextImpl() {
        return i.next();
    }

    #! Ensures a filter hash is a valid top-level Qdrant filter
    /** Qdrant requires filter objects to have \c must, \c should, or \c must_not at the top level.
        Comparison conditions (with \c key field) need to be wrapped in a \c must array.
        @param filter the filter hash to check
        @return a valid top-level Qdrant filter
    */
    private hash<auto> ensureTopLevelFilter(hash<auto> filter) {
        if (filter.hasKey("must") || filter.hasKey("should") || filter.hasKey("must_not")) {
            return filter;
        }
        return {"must": (filter,)};
    }

    #! Processes a where_cond hash into a Qdrant filter hash
    /** @param where_cond the where condition; either a DataProvider expression tree (with \c exp key)
        or a plain hash of field: value equality conditions
        @return the Qdrant filter hash
    */
    private *hash<auto> processWhereCondition(hash<auto> where_cond) {
        # Check if this is a DataProvider expression
        if (where_cond.exp) {
            return processExpressionArg(cast<hash<DataProviderExpression>>(where_cond));
        }

        # Plain hash: convert each key: value pair to equality conditions; each key is a field path
        list<auto> conditions;
        foreach hash<auto> pair in (where_cond.pairIterator()) {
            if (pair.value.typeCode() == NT_HASH && pair.value.hasKey("op")) {
                throw "WHERE-ERROR", sprintf("use searchRecords() for operator %y on field %y",
                    pair.value.op, pair.key);
            }
            push conditions, processExpressionArg(<DataProviderExpression>{
                "exp": DP_SEARCH_OP_EQ,
                "args": (<DataProviderFieldReference>{"field": pair.key}, pair.value),
            });
        }
        if (conditions.size() == 1) {
            return conditions[0];
        }
        return {"must": conditions};
    }
}
}
