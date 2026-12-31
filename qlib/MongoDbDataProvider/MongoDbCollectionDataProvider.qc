# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MongoDbCollectionDataProvider class definition

/* MongoDbCollectionDataProvider.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

public namespace MongoDbDataProvider {
#! Returns True if a MongoDB filter hash contains at least one effective condition (ignoring \c $comment)
bool sub mongo_filter_has_condition(hash<auto> filter) {
    foreach string key in (keys filter) {
        if (key != "$comment") {
            return True;
        }
    }
    return False;
}

#! Returns True if the value is a template reference, a data provider operator, or an expression, typed or not
/** The server would compare such a hash with the documents as it is: no document equals it, so an operator such as
    \c $ne would fit every document
*/
bool sub is_data_provider_condition_value(hash<auto> val) {
    if (val.hasKey("op") && val.hasKey("arg")) {
        return val.size() == (val.hasKey("op_args") ? 3 : 2) && val.op.typeCode() == NT_STRING
            && (DefaultGenericSearchOpMap{val.op} || OperatorAliasMap{val.op});
    }
    if (val.hasKey("exp") && val.hasKey("args")) {
        return val.size() == 2 && val.exp.typeCode() == NT_STRING && val.args.typeCode() == NT_LIST;
    }
    return val.hasKey("tmpl_context") && val.tmpl_context.typeCode() == NT_STRING
        && val.hasKey("tmpl_value") && val.tmpl_value.typeCode() == NT_STRING
        && val.hasKey("raw") && val.raw.typeCode() == NT_STRING;
}

#! Recursively validates a MongoDB filter node
/** Unset values (\c NOTHING), template references and provider operators are refused. Query
    predicates require non-empty \c $and and \c $or lists. Mutations also refuse empty condition hashes.
*/
sub validate_mongo_filter_node(auto node, string key_path, string err_code, string op_name,
        bool mutation = True, bool predicate = True) {
    if (!exists node) {
        throw err_code, sprintf("%s filter contains unset value (NOTHING) for key %y; use NULL to match null",
            op_name, key_path);
    }
    int tc = node.typeCode();
    if (tc == NT_HASH) {
        if (is_data_provider_condition_value(node)) {
            if (node.hasKey("op") || node.hasKey("exp")) {
                throw err_code, sprintf("%s filter contains data provider operator %y for key %y, which is not "
                    "evaluated in a MongoDB filter; use a MongoDB operator", op_name,
                    node.hasKey("op") ? node.op : node.exp, key_path);
            }
            throw err_code, sprintf("%s filter contains a template reference for key %y, "
                "which is not evaluated in a MongoDB filter; use its value or a MongoDB operator", op_name, key_path);
        }
        foreach hash<auto> kv in (node.pairIterator()) {
            if (!exists kv.value) {
                throw err_code, sprintf("%s filter contains unset value (NOTHING) for key %y; use NULL to match null",
                    op_name, kv.key);
            }
            # Logical query predicates take a non-empty list. The same names inside an aggregation
            # expression ($expr) or a literal document have different semantics.
            bool logical = kv.key == "$and" || kv.key == "$or";
            if (!mutation && predicate && logical && kv.value.typeCode() == NT_LIST && !kv.value.size()) {
                throw err_code, sprintf("%s filter %y requires a non-empty list of conditions", op_name, kv.key);
            }
            if (mutation && logical) {
                if (kv.value.typeCode() != NT_LIST || !kv.value.size()) {
                    throw err_code, sprintf("%s filter %y must be a non-empty list of condition hashes",
                        op_name, kv.key);
                }
                foreach auto elem in (kv.value) {
                    if (!exists elem) {
                        throw err_code, sprintf("%s filter contains unset value (NOTHING) for key %y; use NULL to "
                            "match null", op_name, kv.key);
                    }
                    if (elem.typeCode() != NT_HASH) {
                        throw err_code, sprintf("%s filter %y element must be a hash; got type %y",
                            op_name, kv.key, elem.fullType());
                    }
                    validate_mongo_filter_node(elem, kv.key, err_code, op_name);
                    if (!mongo_filter_has_condition(elem)) {
                        throw err_code, sprintf("%s filter %y cannot contain an empty condition hash",
                            op_name, kv.key);
                    }
                }
            } else {
                validate_mongo_filter_node(kv.value, kv.key, err_code, op_name, mutation,
                    (predicate && (logical || kv.key == "$nor")) || kv.key == "$elemMatch");
            }
        }
    } else if (tc == NT_LIST) {
        foreach auto elem in (node) {
            if (!exists elem) {
                throw err_code, sprintf("%s filter contains unset value (NOTHING) in list for key %y; use NULL to "
                    "match null", op_name, key_path);
            }
            int etc = elem.typeCode();
            if (etc == NT_HASH || etc == NT_LIST) {
                validate_mongo_filter_node(elem, key_path, err_code, op_name, mutation, predicate);
            }
        }
    }
}

#! Validates a MongoDB mutation filter before sending a request to the server
/** @param filter the filter value from the request or search condition
    @param allow_match_all True only for multi-document operations (\c updateMany, \c deleteMany,
    \c updateRecords, \c deleteRecords); False for single-document operations (\c updateOne, \c deleteOne,
    \c replaceOne)
    @param match_all_val explicit boolean opt-in to affect every document in the collection when \a filter is missing
    or empty; must be a real @ref bool or @ref nothing
    @param op_name operation name for error messages
    @param err_code exception error code to throw on invalid or empty filter

    @return the validated filter hash to send to the driver

    @note Unset values (@ref nothing) are rejected at any depth (use @ref null to match null values), empty hashes
    inside \c $and or \c $or are rejected, and \c $comment alone does not count as a condition. Explicit \c NULL,
    \c $exists, \c $expr, \c $nor, and empty \c $nin conditions are passed through as written.
*/
hash<auto> sub validate_mongo_mutation_filter(auto filter, bool allow_match_all, auto match_all_val, string op_name,
        string err_code) {
    bool match_all = False;
    if (exists match_all_val) {
        if (match_all_val.typeCode() != NT_BOOLEAN) {
            throw err_code, sprintf("%s 'match_all' must be a boolean; got type %y", op_name,
                match_all_val.fullType());
        }
        match_all = match_all_val;
    }
    if (!allow_match_all && match_all) {
        throw err_code, sprintf("%s does not support 'match_all'; a non-empty filter is required", op_name);
    }
    if (!exists filter || filter.typeCode() == NT_NULL) {
        if (allow_match_all && match_all) {
            return {};
        }
        throw err_code, sprintf("%s requires a non-empty filter%s", op_name,
            allow_match_all ? " (or set 'match_all': True to affect every document in the collection)" : "");
    }
    if (filter.typeCode() != NT_HASH) {
        throw err_code, sprintf("%s filter must be a hash; got type %y", op_name, filter.fullType());
    }
    validate_mongo_filter_node(filter, "", err_code, op_name);
    if (!mongo_filter_has_condition(filter)) {
        if (allow_match_all && match_all) {
            return filter;
        }
        throw err_code, sprintf("%s requires a non-empty filter%s", op_name,
            allow_match_all ? " (or set 'match_all': True to affect every document in the collection)" : "");
    }
    return filter;
}

#! MongoDB collection data provider - provides access to documents in a collection
/** Searches use native MongoDB filters, including their rules for missing fields and \c NULL.
    Use <tt>{"a": {"$gt": 50}}</tt> for a range condition. A data provider operator or an unset value
    (\c NOTHING) or an empty \c $and or \c $or list in a query predicate raises \c WHERE-ERROR before the search.
*/
public class MongoDbCollectionDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "MongoDbCollectionDataProvider",
            "supports_read": True,
            "supports_create": True,
            "supports_update": True,
            "supports_upsert": True,
            "supports_delete": True,
            "supports_native_search": True,
            "supports_search_expressions": True,
            "supports_bulk_create": True,
            "supports_bulk_upsert": False,
            "supports_children": True,
            "constructor_options": NOTHING,
            "search_options": SearchOptions,
            "create_options": NOTHING,
            "upsert_options": UpsertOptions,
            "expressions": AbstractDataProvider::GenericExpressions,
            "transaction_management": False,
            "has_record": True,
            "supports_schema": False,
            "children_can_support_apis": True,
            "children_can_support_records": False,
            "children_can_support_observers": False,
        };

        #! Search options
        const SearchOptions = {
            "limit": <DataProviderOptionInfo>{
                "display_name": "Limit",
                "short_desc": "Maximum number of documents to return",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Maximum number of documents to return",
            },
            "skip": <DataProviderOptionInfo>{
                "display_name": "Skip",
                "short_desc": "Number of documents to skip",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Number of documents to skip before returning results",
            },
            "sort": <DataProviderOptionInfo>{
                "display_name": "Sort",
                "short_desc": "Sort specification",
                "type": AbstractDataProviderTypeMap."*hash",
                "desc": "Sort specification hash (field: 1 for ascending, -1 for descending)",
            },
            "projection": <DataProviderOptionInfo>{
                "display_name": "Projection",
                "short_desc": "Fields to include/exclude",
                "type": AbstractDataProviderTypeMap."*hash",
                "desc": "Projection hash (field: 1 to include, 0 to exclude)",
            },
            "match_all": <DataProviderOptionInfo>{
                "display_name": "Match all",
                "short_desc": "Allow updating or deleting every document without a filter",
                "type": AbstractDataProviderType::get(BoolOrNothingType),
                "desc": "If `True`, allows `updateRecords()` or `deleteRecords()` with an omitted or empty "
                    "condition to update or delete every document in the collection",
                "default_value": False,
            },
        };

        #! Upsert options
        const UpsertOptions = {
            "upsert": <DataProviderOptionInfo>{
                "display_name": "Upsert",
                "short_desc": "Create document if not found",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "If `True`, create a new document if no document matches the filter",
                "default_value": True,
            },
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });
    }

    private {
        #! The MongoDB client
        MongoClient client;

        #! The database
        MongoDatabase db;

        #! The collection
        MongoCollection coll;

        #! The collection name
        string coll_name;

        #! Child provider map
        const ChildMap = {
            "insert": Class::forName("MongoDbDataProvider::MongoDbInsertDataProvider"),
            "find": Class::forName("MongoDbDataProvider::MongoDbFindDataProvider"),
            "find-one": Class::forName("MongoDbDataProvider::MongoDbFindOneDataProvider"),
            "count": Class::forName("MongoDbDataProvider::MongoDbCountDataProvider"),
            "update": Class::forName("MongoDbDataProvider::MongoDbUpdateDataProvider"),
            "delete": Class::forName("MongoDbDataProvider::MongoDbDeleteDataProvider"),
            "aggregate": Class::forName("MongoDbDataProvider::MongoDbAggregateDataProvider"),
            "bulk": Class::forName("MongoDbDataProvider::MongoDbBulkDataProvider"),
            "vector-search": Class::forName("MongoDbDataProvider::MongoDbVectorSearchDataProvider"),
        };
    }

    #! Creates the object from a MongoClient, database, and collection name
    constructor(MongoClient client, MongoDatabase db, string coll_name) {
        self.client = client;
        self.db = db;
        self.coll_name = coll_name;
        self.coll = db.getCollection(coll_name);
    }

    #! Returns the data provider name
    string getName() {
        return coll_name;
    }

    #! Returns the data provider description
    *string getDesc() {
        return sprintf("MongoDB collection data provider for collection: %s", coll_name);
    }

    #! Returns the MongoDB collection object
    MongoCollection getCollection() {
        return coll;
    }

    #! Return data provider summary info
    *list<hash<DataProvider::DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        return (
            <DataProviderSummaryInfo>{
                "name": "insert",
                "desc": "Insert documents into the collection",
                "type": "MongoDbInsertDataProvider",
                "supports_request": True,
            },
            <DataProviderSummaryInfo>{
                "name": "find",
                "desc": "Find documents in the collection",
                "type": "MongoDbFindDataProvider",
                "supports_request": True,
            },
            <DataProviderSummaryInfo>{
                "name": "update",
                "desc": "Update documents in the collection",
                "type": "MongoDbUpdateDataProvider",
                "supports_request": True,
            },
            <DataProviderSummaryInfo>{
                "name": "delete",
                "desc": "Delete documents from the collection",
                "type": "MongoDbDeleteDataProvider",
                "supports_request": True,
            },
            <DataProviderSummaryInfo>{
                "name": "aggregate",
                "desc": "Run aggregation pipeline on the collection",
                "type": "MongoDbAggregateDataProvider",
                "supports_request": True,
            },
            <DataProviderSummaryInfo>{
                "name": "bulk",
                "desc": "Execute bulk write operations",
                "type": "MongoDbBulkDataProvider",
                "supports_request": True,
            },
        );
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any
    */
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown

        @see getChildProviderEx()
    */
    private *DataProvider::AbstractDataProvider getChildProviderImpl(string name) {
        *Class cls = ChildMap{name};
        if (!cls) {
            return;
        }
        return cls.newObject(client, db, coll);
    }

    #! Returns data provider static info
    private hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns the record type for this provider
    /** Returns NOTHING since MongoDB is schemaless.
        This allows any fields to be used in queries.
    */
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        # MongoDB is schemaless, so return NOTHING to allow any fields
        return NOTHING;
    }

    #! Keeps plain hashes as native MongoDB filters while validating typed DPQL expressions
    private *hash<auto> getSearchExpressionIntern(*hash<auto> where_cond, *hash<auto> search_options) {
        if (where_cond instanceof hash<DataProviderExpression>) {
            return processSearchParameters(where_cond, search_options);
        }
        return where_cond;
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria: either a native MongoDB filter hash or a read-only DPQL
        @ref DataProvider::DataProviderExpression "DataProviderExpression"
        @param search_options the search options after processing by validateSearchOptions()

        @see requestSearchRecordsImpl()
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(
            *hash<auto> where_cond, *hash<auto> search_options) {
        if (where_cond instanceof hash<DataProviderExpression>) {
            bool uses_text = False;
            *hash<auto> mongo_filter = translateDpqlToMongo(
                cast<hash<DataProviderExpression>>(where_cond), True, \uses_text);
            if (!exists mongo_filter) {
                throw "WHERE-ERROR", sprintf("DPQL expression %y cannot be translated directly to a MongoDB "
                    "filter; use searchQuery() with allow_local=True for local evaluation", where_cond);
            }
            return new MongoDbRecordIterator(coll, mongo_filter, search_options);
        }
        if (where_cond) {
            validate_mongo_filter_node(where_cond, "", "WHERE-ERROR", "searchRecords", False);
        }
        return new MongoDbRecordIterator(coll, where_cond, search_options);
    }

    #! Declares exact native query capabilities for this MongoDB collection (qore#10458)
    /** Every capability starts @ref False and is enabled only when this query is proven to execute with exact
        @ref DataProvider::DataProviderQuery "DataProviderQuery" three-valued logic on MongoDB. Values are passed as
        typed BSON values (never interpolated as text); anything not proven exact runs locally (or is refused when
        @c allow_local is @ref False).

        @since MongoDbDataProvider 1.5
    */
    private hash<DataProviderQueryCapabilities> getQueryCapabilitiesImpl(*hash<DataProviderQuery> query,
            *hash<DataProviderQueryOptions> query_opts) {
        hash<string, bool> ops = {
            DP_OP_AND: True,
            DP_OP_OR: True,
            DP_SEARCH_OP_NOT: True,
            DP_OP_EXISTS: True,
            DP_SEARCH_OP_EQ: True,
            DP_SEARCH_OP_NE: True,
            DP_SEARCH_OP_LT: True,
            DP_SEARCH_OP_LE: True,
            DP_SEARCH_OP_GT: True,
            DP_SEARCH_OP_GE: True,
            DP_SEARCH_OP_IN: True,
            DP_SEARCH_OP_BETWEEN: True,
            DP_OP_REGEX_MATCH: True,
        };

        if (!query) {
            return <DataProviderQueryCapabilities>{
                "complete_results": True,
                "supported_operators": ops,
            };
        }

        bool allow_text = boolean(query_opts && query_opts.source_text);
        bool is_grouped = boolean(query.group_by);
        if (!is_grouped && query.output) {
            foreach hash<DataProviderQueryOutput> o in (query.output) {
                if (exists o.aggregate) {
                    is_grouped = True;
                    break;
                }
            }
        }

        # Default every capability to False; prove each one True for this specific query
        bool can_where = False;
        bool where_uses_text = False;
        if (!query.where_cond) {
            can_where = True;
        } else if (exists translateDpqlToMongo(query.where_cond, allow_text, \where_uses_text)) {
            can_where = True;
        }

        # Output, group_by, having, and order_by stay local (MongoDB is schemaless, lacks NULLS LAST on ascending
        # sort, and compares mixed types/arrays differently in $sort)
        bool no_local_blocking = !query.order_by && !is_grouped && !query.having
            && (!query.where_cond || can_where);
        bool can_limit = !exists query.limit || query.limit == 0 || no_local_blocking;
        bool can_offset = !exists query.offset || query.offset == 0 || no_local_blocking;

        return <DataProviderQueryCapabilities>{
            "complete_results": True,
            "supports_where": can_where,
            "supports_output": False,
            "supports_group_by": False,
            "supports_having": False,
            "supports_order_by": False,
            "supports_mixed_order_direction": False,
            "supports_nulls_last": False,
            "supports_limit": can_limit,
            "supports_offset": can_offset,
            "supports_exact_text": !where_uses_text,
            "supports_exact_decimal_sum": False,
            "supports_count_requests": False,
            "supported_operators": ops,
        };
    }

    #! Executes pushed @ref DataProvider::DataProviderQuery "DataProviderQuery" clauses natively on MongoDB
    /** @since MongoDbDataProvider 1.5
    */
    private AbstractDataProviderRecordIterator searchQueryImpl(hash<DataProviderQueryPlan> plan) {
        hash<auto> spec = plan.execution_spec;
        hash<DataProviderQuery> query = spec.query;
        bool allow_text = boolean(spec.query_opts && spec.query_opts.source_text);

        *hash<auto> mongo_filter;
        if (spec.source_where) {
            bool uses_text = False;
            mongo_filter = translateDpqlToMongo(spec.source_where, allow_text, \uses_text);
            if (!exists mongo_filter) {
                throw "QUERY-INTERNAL-ERROR", sprintf("pushed MongoDB where_cond could not be translated: %y",
                    spec.source_where);
            }
        }

        hash<auto> mongo_opts = spec.search_options ?? {};
        if (spec.push_limit && exists query.limit) {
            mongo_opts.limit = query.limit;
        }
        if (spec.push_offset && exists query.offset) {
            mongo_opts.skip = query.offset;
        }

        AbstractDataProviderRecordIterator src = new MongoDbRecordIterator(coll, mongo_filter, mongo_opts);
        return new DataProviderQueryRecordIterator(src, spec);
    }

    #! Returns @ref True if a field name can be pushed directly to a MongoDB filter
    /** Rejects empty names, names starting with \c $, names containing \c . (nested paths traverse arrays in
        MongoDB, differing from local evaluation), and names containing NUL bytes.
    */
    static bool isPushableMongoField(string field) {
        return field.val() && !field.startsWith("$") && field.find(".") < 0 && field.find("\0") < 0;
    }

    #! Returns the BSON \c $type name for a scalar literal that can be compared with exact 3VL semantics in MongoDB,
    #! or @ref nothing if the comparison must stay local
    /** Exact safe integers (\c [-2^53, 2^53]) compare identically across BSON \c int32, \c int64, \c double, and
        \c decimal128. \c NT_FLOAT, \c NT_NUMBER (Decimal128 vs IEEE-754 double / >34-digit precision), integers
        outside \c [-2^53, 2^53], dates with sub-millisecond microseconds, and strings when \a allow_text is
        @ref False all stay local.
    */
    static *string mongoLiteralBsonType(auto val, bool allow_text) {
        int tc = val.typeCode();
        if (tc == NT_INT) {
            # Safe IEEE-754 integer range: exact against int32, int64, double, and Decimal128
            if (val >= -9007199254740992 && val <= 9007199254740992) {
                return "number";
            }
            return NOTHING;
        }
        if (tc == NT_BOOLEAN) {
            return "bool";
        }
        if (tc == NT_DATE) {
            # BSON Date has millisecond precision only
            if ((val.microseconds() % 1000) != 0) {
                return NOTHING;
            }
            return "date";
        }
        if (tc == NT_STRING) {
            return allow_text ? "string" : NOTHING;
        }
        return NOTHING;
    }

    #! Translates a DPQL @ref DataProvider::DataProviderExpression "DataProviderExpression" into an exact MongoDB
    #! filter hash, or returns @ref nothing if any node cannot be pushed with exact 3VL semantics
    /** Every pushed field comparison includes \c {"$type": <bson_type>, "$not": {"$type": "array"}} so MongoDB never
        matches array elements or values of incompatible types, and numeric inequality/ordering excludes \c NaN.
    */
    static *hash<auto> translateDpqlToMongo(hash<DataProviderExpression> exp, bool allow_text,
            reference<bool> uses_text) {
        string op = exp.exp;
        list<auto> args = exp.args;

        # Logical AND / OR
        if (op == DP_OP_AND || op == DP_OP_OR) {
            if (!args) {
                return NOTHING;
            }
            list<hash<auto>> sub_filters = ();
            foreach auto a in (args) {
                if (!(a instanceof hash<DataProviderExpression>)) {
                    return NOTHING;
                }
                *hash<auto> sf = translateDpqlToMongo(cast<hash<DataProviderExpression>>(a), allow_text, \uses_text);
                if (!exists sf) {
                    return NOTHING;
                }
                push sub_filters, sf;
            }
            if (sub_filters.size() == 1) {
                return sub_filters[0];
            }
            return {(op == DP_OP_AND ? "$and" : "$or"): sub_filters};
        }

        # Field existence (top-level non-dotted field only)
        if (op == DP_OP_EXISTS) {
            if (args.size() != 1 || !(args[0] instanceof hash<DataProviderFieldReference>)) {
                return NOTHING;
            }
            string field = cast<hash<DataProviderFieldReference>>(args[0]).field;
            if (!isPushableMongoField(field)) {
                return NOTHING;
            }
            return {(field): {"$exists": True}};
        }

        # Logical NOT: only push 2-valued or NaN-free opposite operators (never $nor, which makes missing True)
        if (op == DP_SEARCH_OP_NOT) {
            if (args.size() != 1 || !(args[0] instanceof hash<DataProviderExpression>)) {
                return NOTHING;
            }
            hash<DataProviderExpression> inner = cast<hash<DataProviderExpression>>(args[0]);
            string iop = inner.exp;
            if (iop == DP_OP_EXISTS) {
                if (inner.args.size() != 1 || !(inner.args[0] instanceof hash<DataProviderFieldReference>)) {
                    return NOTHING;
                }
                string field = cast<hash<DataProviderFieldReference>>(inner.args[0]).field;
                if (!isPushableMongoField(field)) {
                    return NOTHING;
                }
                return {(field): {"$exists": False}};
            }
            if (iop == DP_SEARCH_OP_EQ || iop == DP_SEARCH_OP_NE
                    || iop == DP_SEARCH_OP_LT || iop == DP_SEARCH_OP_LE
                    || iop == DP_SEARCH_OP_GT || iop == DP_SEARCH_OP_GE) {
                if (inner.args.size() != 2) {
                    return NOTHING;
                }
                # !(f == NULL) <=> f != NULL, and !(f != NULL) <=> f == NULL (2-valued)
                if ((iop == DP_SEARCH_OP_EQ || iop == DP_SEARCH_OP_NE)
                        && (inner.args[0].typeCode() == NT_NULL || inner.args[1].typeCode() == NT_NULL)) {
                    hash<DataProviderExpression> flipped = <DataProviderExpression>{
                        "exp": iop == DP_SEARCH_OP_EQ ? DP_SEARCH_OP_NE : DP_SEARCH_OP_EQ,
                        "args": inner.args,
                    };
                    return translateDpqlToMongo(flipped, allow_text, \uses_text);
                }
                # For non-numeric types (bool, date, string) where NaN does not exist, !(a op v) <=> a opposite v
                auto lit = inner.args[0] instanceof hash<DataProviderFieldReference> ? inner.args[1] : inner.args[0];
                *string btype = mongoLiteralBsonType(lit, allow_text);
                if (!exists btype || btype == "number") {
                    # Numeric !(a op v) differs from opposite op when a is NaN (3VL: !(NaN == 5) is True)
                    return NOTHING;
                }
                hash<string, string> opp_map = {
                    DP_SEARCH_OP_EQ: DP_SEARCH_OP_NE,
                    DP_SEARCH_OP_NE: DP_SEARCH_OP_EQ,
                    DP_SEARCH_OP_LT: DP_SEARCH_OP_GE,
                    DP_SEARCH_OP_LE: DP_SEARCH_OP_GT,
                    DP_SEARCH_OP_GT: DP_SEARCH_OP_LE,
                    DP_SEARCH_OP_GE: DP_SEARCH_OP_LT,
                };
                hash<DataProviderExpression> flipped = <DataProviderExpression>{
                    "exp": opp_map{iop},
                    "args": inner.args,
                };
                return translateDpqlToMongo(flipped, allow_text, \uses_text);
            }
            return NOTHING;
        }

        # Scalar comparisons: ==, !=, <, <=, >, >=
        if (op == DP_SEARCH_OP_EQ || op == DP_SEARCH_OP_NE
                || op == DP_SEARCH_OP_LT || op == DP_SEARCH_OP_LE
                || op == DP_SEARCH_OP_GT || op == DP_SEARCH_OP_GE) {
            if (args.size() != 2) {
                return NOTHING;
            }
            *string field;
            auto lit;
            string eff_op = op;
            if (args[0] instanceof hash<DataProviderFieldReference>
                    && !(args[1] instanceof hash<DataProviderFieldReference>)
                    && !(args[1] instanceof hash<DataProviderExpression>)) {
                field = cast<hash<DataProviderFieldReference>>(args[0]).field;
                lit = args[1];
            } else if (args[1] instanceof hash<DataProviderFieldReference>
                    && !(args[0] instanceof hash<DataProviderFieldReference>)
                    && !(args[0] instanceof hash<DataProviderExpression>)) {
                field = cast<hash<DataProviderFieldReference>>(args[1]).field;
                lit = args[0];
                if (op == DP_SEARCH_OP_LT) {
                    eff_op = DP_SEARCH_OP_GT;
                } else if (op == DP_SEARCH_OP_LE) {
                    eff_op = DP_SEARCH_OP_GE;
                } else if (op == DP_SEARCH_OP_GT) {
                    eff_op = DP_SEARCH_OP_LT;
                } else if (op == DP_SEARCH_OP_GE) {
                    eff_op = DP_SEARCH_OP_LE;
                }
            } else {
                return NOTHING;
            }
            if (!isPushableMongoField(field)) {
                return NOTHING;
            }
            # Explicit NULL comparisons (Section 3.1: == NULL matches null and missing, NOT arrays containing null)
            if (lit.typeCode() == NT_NULL) {
                if (eff_op == DP_SEARCH_OP_EQ) {
                    return {(field): {"$eq": NULL, "$not": {"$type": "array"}}};
                }
                if (eff_op == DP_SEARCH_OP_NE) {
                    return {"$or": ({(field): {"$type": "array"}}, {(field): {"$ne": NULL}})};
                }
                return NOTHING;
            }
            *string btype = mongoLiteralBsonType(lit, allow_text);
            if (!exists btype) {
                return NOTHING;
            }
            if (btype == "string") {
                uses_text = True;
            }
            if (eff_op == DP_SEARCH_OP_EQ) {
                return {(field): {"$eq": lit, "$type": btype, "$not": {"$type": "array"}}};
            }
            if (eff_op == DP_SEARCH_OP_NE) {
                if (btype == "number") {
                    return {(field): {"$nin": (lit, @nan@), "$type": "number", "$not": {"$type": "array"}}};
                }
                return {(field): {"$ne": lit, "$type": btype, "$not": {"$type": "array"}}};
            }
            hash<string, string> mop_map = {
                DP_SEARCH_OP_LT: "$lt",
                DP_SEARCH_OP_LE: "$lte",
                DP_SEARCH_OP_GT: "$gt",
                DP_SEARCH_OP_GE: "$gte",
            };
            hash<auto> cond = {
                mop_map{eff_op}: lit,
                "$type": btype,
                "$not": {"$type": "array"},
            };
            if (btype == "number") {
                cond."$ne" = @nan@;
            }
            return {(field): cond};
        }

        # IN list: non-empty homogeneous scalar literals
        if (op == DP_SEARCH_OP_IN) {
            if (args.size() < 2 || !(args[0] instanceof hash<DataProviderFieldReference>)) {
                return NOTHING;
            }
            string field = cast<hash<DataProviderFieldReference>>(args[0]).field;
            if (!isPushableMongoField(field)) {
                return NOTHING;
            }
            list<auto> items = (args.size() == 2 && args[1].typeCode() == NT_LIST) ? args[1] : args[1..];
            if (!items) {
                return NOTHING;
            }
            *string common_btype;
            foreach auto item in (items) {
                *string bt = mongoLiteralBsonType(item, allow_text);
                if (!exists bt) {
                    return NOTHING;
                }
                if (!exists common_btype) {
                    common_btype = bt;
                } else if (common_btype != bt) {
                    return NOTHING;
                }
            }
            if (common_btype == "string") {
                uses_text = True;
            }
            return {(field): {"$in": items, "$type": common_btype, "$not": {"$type": "array"}}};
        }

        # BETWEEN lo AND hi: homogeneous scalar literals
        if (op == DP_SEARCH_OP_BETWEEN) {
            if (args.size() != 3 || !(args[0] instanceof hash<DataProviderFieldReference>)) {
                return NOTHING;
            }
            string field = cast<hash<DataProviderFieldReference>>(args[0]).field;
            if (!isPushableMongoField(field)) {
                return NOTHING;
            }
            *string lo_type = mongoLiteralBsonType(args[1], allow_text);
            *string hi_type = mongoLiteralBsonType(args[2], allow_text);
            if (!exists lo_type || !exists hi_type || lo_type != hi_type) {
                return NOTHING;
            }
            if (lo_type == "string") {
                uses_text = True;
            }
            hash<auto> cond = {
                "$gte": args[1],
                "$lte": args[2],
                "$type": lo_type,
                "$not": {"$type": "array"},
            };
            if (lo_type == "number") {
                cond."$ne" = @nan@;
            }
            return {(field): cond};
        }

        # Regex match (=~): only when allow_text=True and only with flags shared by PCRE2 and MongoDB (i, m, s, x)
        if (op == DP_OP_REGEX_MATCH) {
            if (!allow_text || args.size() < 2 || args.size() > 3
                    || !(args[0] instanceof hash<DataProviderFieldReference>)
                    || args[1].typeCode() != NT_STRING) {
                return NOTHING;
            }
            string field = cast<hash<DataProviderFieldReference>>(args[0]).field;
            string pat = args[1];
            if (!isPushableMongoField(field) || pat.find("\0") >= 0) {
                return NOTHING;
            }
            hash<string, bool> flag_set;
            if (args.size() == 3 && exists args[2]) {
                if (args[2].typeCode() != NT_LIST) {
                    return NOTHING;
                }
                foreach auto opt in (args[2]) {
                    if (opt == "i" || opt == "RE_Caseless") {
                        flag_set.i = True;
                    } else if (opt == "m" || opt == "RE_MultiLine") {
                        flag_set.m = True;
                    } else if (opt == "s" || opt == "RE_DotAll") {
                        flag_set.s = True;
                    } else if (opt == "x" || opt == "RE_Extended") {
                        flag_set.x = True;
                    } else {
                        return NOTHING;
                    }
                }
            }
            uses_text = True;
            hash<auto> cond = {
                "$regex": pat,
                "$type": "string",
                "$not": {"$type": "array"},
            };
            if (flag_set) {
                cond."$options" = (sort(keys flag_set)).join("");
            }
            return {(field): cond};
        }

        return NOTHING;
    }

    #! Creates the given record to the data provider
    /** @param rec a hash representing a single input record
        @param create_options the create options after processing by validateCreateOptions()

        @return the data written to the data provider with the \c _id field populated
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        hash<auto> result = coll.insertOne(rec);
        # Return a new hash with _id to avoid type conflicts
        return {"_id": result.insertedId} + rec;
    }

    #! Returns a buffered inserter for ordered batches of up to 1000 documents
    /** A full block is sent by queueData(), flush() writes the remainder and discard() drops unsent rows.
        Neither discard() nor an error undoes an earlier write. getRecordCount() counts completed blocks only.
        On error the inserter discards the failed block to prevent a later flush() from replaying it.

        Each block uses MongoCollection::insertMany() in order. A write error such as a duplicate key leaves
        the documents before the failing document in the collection and stops the block there. The driver
        does not report the failed index through this API. A lost reply can also leave the outcome unknown.
        Check the collection before retrying. The provider generates an ObjectId on a copy for each missing
        \c _id and returns the IDs with the other columns from createRecordsBulk().
    */
    AbstractDataProviderBulkOperation getBulkInserter(*int block_size) {
        return new MongoDbBulkInserter(self, block_size);
    }

    private *hash<auto> createRecordsBulkImpl(hash<auto> recs, *hash<auto> create_options) {
        list<hash<auto>> docs;
        list<auto> ids;
        foreach hash<auto> doc in (recs.contextIterator()) {
            if (doc._id.typeCode() == NT_NOTHING) {
                doc._id = new ObjectId();
            }
            push ids, doc._id;
            push docs, doc;
            if (docs.size() == AbstractDataProviderBulkOperation::DefaultBlockSize) {
                insertBlock(docs, ids.size() - docs.size());
                docs = ();
            }
        }
        if (docs) {
            insertBlock(docs, ids.size() - docs.size());
        }
        # A scalar in a column block supplies the same value to every document.
        hash<auto!> written = {"_id": ids};
        foreach string field in (keys recs) {
            if (field != "_id") {
                written{field} = recs{field}.typeCode() == NT_LIST ? recs{field}
                    : AbstractDataProcessor::repeatValue(recs{field}, ids.size());
            }
        }
        return written;
    }

    private insertBlock(list<hash<auto>> docs, int completed) {
        on_error {
            if ($1.err == "MONGODB-COLLECTION-ERROR") {
                rethrow "CREATE-RECORD-ERROR", sprintf("ordered insert after %d completed documents in this call: "
                    "a write error leaves the prefix before the failed document inserted, the exact count is "
                    "unknown; check the collection before retrying: %s", completed, $1.desc), $1.arg;
            }
        }
        coll.insertMany(docs);
    }

    #! Updates zero or more records matching the search options
    /** @param set the hash of field data to set
        @param where_cond a hash for identifying the record(s) to be updated
        @param search_options the update options after processing by validateSearchOptions()

        @return the number of records updated
    */
    private int updateRecordsImpl(hash<auto> set, *hash<auto> where_cond,
            *hash<auto> search_options) {
        if (exists search_options.limit) {
            throw "WHERE-ERROR", "updateRecords does not support search option 'limit'";
        }
        if (exists search_options.skip) {
            throw "WHERE-ERROR", "updateRecords does not support search option 'skip'";
        }
        hash<auto> filter = validate_mongo_mutation_filter(where_cond, True, search_options.match_all,
            "updateRecords", "WHERE-ERROR");
        hash<auto> update = {"$set": set};
        hash<auto> result = coll.updateMany(filter, update);
        return result.modifiedCount;
    }

    #! Upserts the given record in the data provider
    /** @param rec a hash representing a single input record
        @param upsert_options the upsert options after processing by validateUpsertOptions()

        @return see @ref db_provider_upsert_results for possible values
    */
    private string upsertRecordImpl(hash<auto> rec, *hash<auto> upsert_options) {
        # Use _id as the filter if present
        hash<auto> filter;
        if (rec._id) {
            filter = {"_id": rec._id};
        } else {
            # Without _id, use all fields as the filter
            filter = rec;
        }

        # Perform an atomic upsert to avoid race conditions
        hash<auto> result = coll.updateOne(filter, {"$set": rec}, {"upsert": True});

        # If upsertedId is present, a new document was inserted; otherwise an existing one was updated
        if (result.upsertedId) {
            return UpsertResultInserted;
        }
        return UpsertResultUpdated;
    }

    #! Deletes zero or more records
    /** @param where_cond a hash for identifying the record(s) to be deleted
        @param search_options the delete options after processing by validateSearchOptions()

        @return the number of records deleted
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        if (exists search_options.limit) {
            throw "WHERE-ERROR", "deleteRecords does not support search option 'limit'";
        }
        if (exists search_options.skip) {
            throw "WHERE-ERROR", "deleteRecords does not support search option 'skip'";
        }
        hash<auto> filter = validate_mongo_mutation_filter(where_cond, True, search_options.match_all,
            "deleteRecords", "WHERE-ERROR");
        hash<auto> result = coll.deleteMany(filter);
        return result.deletedCount;
    }
}

#! Buffers documents with the same fields together so omitted fields stay absent
class MongoDbBulkInserter inherits DataProvider::DefaultBulkInserter {
    constructor(AbstractDataProvider provider, *int block_size)
            : DefaultBulkInserter(provider, min(block_size ?? DefaultBlockSize, DefaultBlockSize)) {
        if (self.block_size <= 0) {
            throw "CREATE-RECORD-ERROR", "the block size must be positive";
        }
    }

    private bool groupByFieldSet() {
        return True;
    }

    # Empty documents are inserted individually and can also leave a successful prefix.
    private flushEmptyRecordsImpl(int count) {
        on_error discard();
        AbstractDataProviderBulkOperation::flushEmptyRecordsImpl(count);
    }

    private flushImpl() {
        on_error discard();
        DefaultBulkInserter::flushImpl();
    }
}
}
