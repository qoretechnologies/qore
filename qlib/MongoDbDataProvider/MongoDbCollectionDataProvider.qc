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
            "supports_bulk_create": True,
            "supports_bulk_upsert": False,
            "supports_children": True,
            "constructor_options": NOTHING,
            "search_options": SearchOptions,
            "create_options": NOTHING,
            "upsert_options": UpsertOptions,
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

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @see requestSearchRecordsImpl()
    */
    private AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(
            *hash<auto> where_cond, *hash<auto> search_options) {
        if (where_cond) {
            validate_mongo_filter_node(where_cond, "", "WHERE-ERROR", "searchRecords", False);
        }
        return new MongoDbRecordIterator(coll, where_cond, search_options);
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
