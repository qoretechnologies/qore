# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore QdrantCollectionTableDataProvider class definition

/* QdrantCollectionTableDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Per-collection data provider implementing record-based CRUD and vector search
/** Exposes a Qdrant collection as a record-based data provider with support for:
    - \b Search (DPAT_FIND): vector similarity search with filtering and pagination
    - \b Create/Upsert: insert or replace points with vectors and payloads
    - \b Update: modify payload and/or vector data on existing points
    - \b Delete: remove points by ID
    - \b Bulk create/upsert: batch point upserts for high-throughput ingestion

    Use the \c filter search option to pass Qdrant filter conditions (\c must, \c should, \c must_not clauses).

    Search expressions compare payload fields. A missing field does not satisfy a comparison, even under
    negation. \c isNull and equality to \c NULL or \c NOTHING use Qdrant's \c is_empty condition, which matches
    absent fields, null values and empty arrays. Their opposites require a nonempty field. Range and membership
    tests reject missing arguments. Both endpoints of \c between are included. Empty logical argument lists
    raise \c WHERE-ERROR before the request.

    Updates and deletes select points by \c id alone. Use an ID or a list of IDs in a hash, or an equality
    or membership expression on \c id.

    @note Corresponds to: POST /collections/{name}/points/query (search),
    PUT /collections/{name}/points (create/upsert),
    POST /collections/{name}/points/payload (update payload),
    PUT /collections/{name}/points/vectors (update vectors),
    POST /collections/{name}/points/batch (update vectors and payload together),
    POST /collections/{name}/points/delete (delete)
*/
public class QdrantCollectionTableDataProvider inherits QdrantDataProviderBase {
    public {
        #! Write operation query parameter names
        const WriteQueryArgs = ("wait", "ordering");

        #! Write operation options (shared by create, upsert, update, delete)
        const WriteOptions = {
            "wait": <DataProviderOptionInfo>{
                "display_name": "Wait",
                "short_desc": "Wait for operation to complete",
                "type": AbstractDataProviderTypeMap."*softbool",
                "desc": "If true, wait for changes to actually happen; if false (default), the request "
                    "returns immediately after acknowledging",
            },
            "ordering": <DataProviderOptionInfo>{
                "display_name": "Ordering",
                "short_desc": "Write ordering guarantees",
                "type": AbstractDataProviderTypeMap."*string",
                "desc": "The write ordering guarantees for the operation",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "weak", "desc": "Weak ordering; fastest, no guarantees"},
                    <AllowedValueInfo>{"value": "medium", "desc": "Medium ordering; wait for local persistence"},
                    <AllowedValueInfo>{"value": "strong", "desc": "Strong ordering; wait for all replicas"},
                ),
            },
        };

        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "desc": "Qdrant collection table data provider; provides record-based CRUD operations on a "
                "Qdrant collection including vector similarity search, point create/upsert/update/delete, "
                "and bulk operations. Use the `filter` search option to pass Qdrant filter conditions",
            "type": "QdrantCollectionTableDataProvider",
            "constructor_options": QdrantDataProvider::ConstructorOptions,
            "has_record": True,
            "supports_read": True,
            "supports_native_search": True,
            "supports_create": True,
            "supports_upsert": True,
            "supports_update": True,
            "supports_delete": True,
            "supports_bulk_create": True,
            "supports_bulk_upsert": True,
            "expressions": cast<hash<string, hash<DataProviderExpressionInfo>>>(
                map {$1.key: $1.value.exp}, QdrantExpressions.pairIterator()
            ),
            "supports_search_expressions": True,
            "create_options": WriteOptions,
            "upsert_options": WriteOptions,
            "search_options": GenericRecordSearchOptions{"columns", "limit", "offset", "requires_result"} + {
                "query": <DataProviderOptionInfo>{
                    "display_name": "Query",
                    "short_desc": "Query vector for similarity search",
                    "type": AbstractDataProviderTypeMap."*softlist",
                    "desc": "The query vector to use for similarity search",
                    "example_value": (0.2, 0.1, 0.9, 0.7),
                },
                "using": <DataProviderOptionInfo>{
                    "display_name": "Using",
                    "short_desc": "Named vector to query against",
                    "type": AbstractDataProviderTypeMap."*string",
                    "desc": "The name of the named vector to use for the search; if not specified, the default "
                        "vector is used",
                },
                "filter": <DataProviderOptionInfo>{
                    "display_name": "Filter",
                    "short_desc": "Qdrant filter conditions",
                    "type": AbstractDataProviderTypeMap."*hash",
                    "desc": "Qdrant filter conditions with `must`, `should`, and `must_not` clauses",
                },
                "score_threshold": <DataProviderOptionInfo>{
                    "display_name": "Score threshold",
                    "short_desc": "Minimum score cutoff",
                    "type": AbstractDataProviderTypeMap."*float",
                    "desc": "The minimum score threshold; points with a score below this value will be excluded",
                },
                "prefetch": <DataProviderOptionInfo>{
                    "display_name": "Prefetch",
                    "short_desc": "Prefetch config for hybrid/multi-stage search",
                    "type": AbstractDataProviderTypeMap."auto",
                    "desc": "Prefetch queries for hybrid search; can be a list of query objects or a single query "
                        "object for multi-stage search pipelines",
                },
                "params": <DataProviderOptionInfo>{
                    "display_name": "Params",
                    "short_desc": "Search engine params",
                    "type": AbstractDataProviderTypeMap."*hash",
                    "desc": "Additional search parameters such as `hnsw_ef`, `exact`, `quantization`, and other "
                        "engine-specific options",
                },
                "with_payload": <DataProviderOptionInfo>{
                    "display_name": "With payload",
                    "short_desc": "Include payload in results",
                    "type": AbstractDataProviderTypeMap."*softbool",
                    "desc": "Whether to return payload data with results; default: `True`",
                },
                "with_vector": <DataProviderOptionInfo>{
                    "display_name": "With vector",
                    "short_desc": "Include vectors in results",
                    "type": AbstractDataProviderTypeMap."*softbool",
                    "desc": "Whether to return vectors with results",
                },
                "lookup_from": <DataProviderOptionInfo>{
                    "display_name": "Lookup from",
                    "short_desc": "Lookup vectors from another collection",
                    "type": AbstractDataProviderTypeMap."*hash",
                    "desc": "Configuration to look up vectors from another collection for the search",
                },
            } + WriteOptions,
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! Record type
        const RecordType = new QdrantScoredPointRecordType();
    }

    private {
        #! The collection name
        string collection_name;
    }

    #! Creates the object from a REST connection and collection name
    constructor(RestClientIo::RestClientIo rest, string collection_name) : QdrantDataProviderBase(rest) {
        self.collection_name = collection_name;
    }

    #! Returns the data provider name
    string getName() {
        return collection_name;
    }

    #! Returns the data provider description
    *string getDesc() {
        return sprintf("Qdrant collection %y table data provider for `%s`", collection_name, rest.getSafeUrl());
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()
    */
    private DataProvider::AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        return new QdrantSearchRecordIterator(rest, collection_name, where_cond, search_options);
    }

    #! Checks the top-level fields of a point write
    /** Custom fields belong inside \c payload. A search result can also contain read-only fields such as
        \c score, which cannot be written to a point.

        @param rec the fields to write
        @param update when set, only the vector and payload can change

        @throw QDRANT-CREATE-ERROR a field would be lost when writing the point
        @throw QDRANT-UPDATE-ERROR a field cannot be updated
    */
    static validatePointFields(hash<auto> rec, bool update = False) {
        foreach string field in (keys rec) {
            if (field != "vector" && field != "payload" && (update || field != "id")) {
                if (update) {
                    throw "QDRANT-UPDATE-ERROR", sprintf("cannot update point field %y, only 'vector' and 'payload' "
                        "can be updated", field);
                }
                throw "QDRANT-CREATE-ERROR", sprintf("unknown point field %y, put custom fields in 'payload'", field);
            }
        }
    }

    #! Creates a new point in the collection
    /** @param rec the record to create; must contain <tt>id</tt> and <tt>vector</tt>, optionally <tt>payload</tt>
        @param create_options the create options after processing by validateCreateOptions()

        @return the input record after the write request succeeds
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        validatePointFields(rec);
        hash<auto> point = {"id": rec.id, "vector": rec.vector};
        if (rec.payload) {
            point.payload = rec.payload;
        }
        string uri = buildWriteUri("/points", create_options);
        rest.restPut(uri, {"points": (point,)});
        return rec;
    }

    #! Upserts a point in the collection (same as create for Qdrant)
    /** @param rec the record to upsert; must contain <tt>id</tt> and <tt>vector</tt>, optionally <tt>payload</tt>
        @param upsert_options the upsert options after processing by validateUpsertOptions()

        @return \c UpsertResultInserted for both insertion and replacement
    */
    private string upsertRecordImpl(hash<auto> rec, *hash<auto> upsert_options) {
        createRecordImpl(rec, upsert_options);
        return UpsertResultInserted;
    }

    #! Updates one or more points in the collection
    /** @param set the hash of field data to set; supports <tt>payload</tt> (hash) and/or <tt>vector</tt> (list).
        When both are present, one batch request sends the vector update followed by the payload update.
        @param where_cond a hash or expression selecting points by \c id alone
        @param search_options the search options after processing by validateSearchOptions()

        @return the number of distinct IDs found before the update request

        @throw QDRANT-UPDATE-ERROR the update fields or the ID selection are invalid
    */
    private int updateRecordsImpl(hash<auto> set, *hash<auto> where_cond, *hash<auto> search_options) {
        validatePointFields(set, True);
        foreach string key in (("vector", "payload")) {
            if (set.hasKey(key) && (!exists set{key} || set{key}.typeCode() == NT_NULL)) {
                throw "QDRANT-UPDATE-ERROR", sprintf("cannot update collection %y: field %y cannot be set to empty",
                    collection_name, key);
            }
        }
        list<auto> id_list = getPointIds(where_cond, "update");

        *hash<auto> payload_data = set.payload;
        *auto vector_data = set.vector;

        if (!exists vector_data && !payload_data) {
            throw "QDRANT-UPDATE-ERROR", sprintf("nothing to update in collection %y; 'set' must contain "
                "'payload' and/or 'vector' fields", collection_name);
        }

        id_list = getExistingPointIds(id_list);
        if (!id_list) {
            return 0;
        }

        if (exists vector_data && payload_data) {
            # Use batch API to update both vector and payload in one request
            list<hash<auto>> vector_points;
            foreach auto id in (id_list) {
                push vector_points, {"id": id, "vector": vector_data};
            }
            list<hash<auto>> operations = (
                {"update_vectors": {"points": vector_points}},
                {"set_payload": {"payload": payload_data, "points": id_list}},
            );
            string uri = buildWriteUri("/points/batch", search_options);
            rest.restPost(uri, {"operations": operations});
        } else if (exists vector_data) {
            list<hash<auto>> vector_points;
            foreach auto id in (id_list) {
                push vector_points, {"id": id, "vector": vector_data};
            }
            string uri = buildWriteUri("/points/vectors", search_options);
            rest.restPut(uri, {"points": vector_points});
        } else {
            string uri = buildWriteUri("/points/payload", search_options);
            rest.restPost(uri, {"payload": payload_data, "points": id_list});
        }

        return id_list.size();
    }

    #! Deletes one or more points from the collection
    /** @param where_cond a hash or expression selecting points by \c id alone
        @param search_options the search options after processing by validateSearchOptions()

        @return the number of distinct IDs found before the delete request

        @throw QDRANT-DELETE-ERROR the ID selection is invalid
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        list<auto> id_list = getExistingPointIds(getPointIds(where_cond, "delete"));
        if (!id_list) {
            return 0;
        }
        string uri = buildWriteUri("/points/delete", search_options);
        rest.restPost(uri, {"points": id_list});
        return id_list.size();
    }

    private *hash<auto> createRecordsBulkImpl(hash<auto> recs, *hash<auto> create_options) {
        string uri = buildWriteUri("/points", {"wait": True} + create_options);
        QdrantCollectionBulkOperation op(self, rest, collection_name, NOTHING, uri);
        on_error op.discard();
        foreach hash<auto> point in (recs.contextIterator()) {
            op.queueData(point);
        }
        op.flush();
        hash<auto!> written;
        foreach string field in (keys recs) {
            written{field} = recs{field}.typeCode() == NT_LIST ? recs{field}
                : AbstractDataProcessor::repeatValue(recs{field}, op.getRecordCount());
        }
        return written;
    }

    private *list<string> upsertRecordsBulkImpl(hash<auto> recs, *hash<auto> upsert_options) {
        hash<auto> written = createRecordsBulkImpl(recs, upsert_options);
        # As for a single point the API reports success without distinguishing replacement.
        return map UpsertResultVerified, written.firstValue();
    }

    #! Returns a bulk insert operation object for this data provider
    /** @param block_size the number of records in a block

        @return a bulk insert operation object for this data provider
    */
    DataProvider::AbstractDataProviderBulkOperation getBulkInserter(*int block_size) {
        return new QdrantCollectionBulkOperation(self, rest, collection_name, block_size);
    }

    #! Returns a bulk upsert operation object for this data provider
    /** @param block_size the number of records in a block

        @return a bulk upsert operation object for this data provider

        @note In Qdrant, the upsert endpoint has insert-or-replace semantics, so both bulk insert
        and bulk upsert use the same operation
    */
    DataProvider::AbstractDataProviderBulkOperation getBulkUpserter(*int block_size) {
        return new QdrantCollectionBulkOperation(self, rest, collection_name, block_size);
    }

    #! Returns the record type
    private *hash<string, DataProvider::AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return RecordType.getFields();
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Accepts foreign field names since Qdrant payload fields are dynamic and not part of the record type
    bool searchAcceptsForeignField(string field) {
        return True;
    }

    #! Extracts and validates point ID(s) from where_cond
    /** @param where_cond the where condition; must identify point ID(s) only — can be a plain hash or a
        \c DataProviderExpression (when \c supports_search_expressions is True, the framework
        converts plain hashes to expressions before calling the implementation)
        @param operation the operation name for error messages

        @return a non-empty list of validated point IDs
    */
    private list<auto> getPointIds(*auto where_cond, string operation) {
        if (!where_cond) {
            throw "QDRANT-" + operation.upr() + "-ERROR", sprintf("missing 'id' field in where_cond to identify "
                "point(s) to %s in collection %y", operation, collection_name);
        }

        # Handle DataProviderExpression where_cond (from framework search expression conversion)
        if (where_cond instanceof hash<DataProviderExpression>) {
            return extractIdsFromExpression(cast<hash<DataProviderExpression>>(where_cond), operation);
        }

        if (where_cond.typeCode() != NT_HASH) {
            throw "QDRANT-" + operation.upr() + "-ERROR", sprintf("where_cond must be a hash identifying "
                "point(s) to %s in collection %y; got type %y", operation, collection_name, where_cond.fullType());
        }
        hash<auto> id_cond = cast<hash>(where_cond);
        if (id_cond.size() != 1 || !id_cond.hasKey("id")) {
            throw "QDRANT-" + operation.upr() + "-ERROR", sprintf("only the 'id' field is supported in where_cond "
                "for %s in collection %y; got fields: %y", operation, collection_name, keys id_cond);
        }
        return validatePointIdList(id_cond.id, operation);
    }

    #! Returns the IDs of the points that exist in the collection, each one once
    /** The service does not report how many points a write changes, so the points are looked up with one request before
        the write.

        @param ids the point IDs to look up

        @return the IDs as the service writes them
    */
    private list<auto> getExistingPointIds(list<auto> ids) {
        *list<auto> points = doQdrantPost(collectionPath(collection_name, "/points"), {
            "ids": ids,
            "with_payload": False,
            "with_vector": False,
        });
        hash<string, bool> found = {};
        list<auto!> rv = ();
        foreach auto point in (points) {
            # an integer ID and a string ID with the same digits are different IDs
            string key = point.id.typeCode() + ":" + point.id;
            if (!found{key}) {
                found{key} = True;
                push rv, point.id;
            }
        }
        return rv;
    }

    #! Validates that a point ID or list of point IDs is non-empty and contains only valid Qdrant point IDs
    private list<auto> validatePointIdList(auto raw, string operation) {
        string err = "QDRANT-" + operation.upr() + "-ERROR";
        if (!exists raw || raw.typeCode() == NT_NULL) {
            throw err, sprintf("unset or NULL 'id' value is not allowed for %s in collection %y", operation,
                collection_name);
        }
        list<auto> items = raw.typeCode() == NT_LIST ? raw : (raw,);
        if (!items.size()) {
            throw err, sprintf("empty 'id' list is not allowed for %s in collection %y", operation, collection_name);
        }
        list<auto> rv = ();
        foreach auto item in (items) {
            if (!exists item || item.typeCode() == NT_NULL) {
                throw err, sprintf("unset or NULL element in 'id' list is not allowed for %s in collection %y",
                    operation, collection_name);
            }
            int tc = item.typeCode();
            if (tc == NT_INT) {
                if (item < 0) {
                    throw err, sprintf("negative integer point id %d is not allowed for %s in collection %y",
                        item, operation, collection_name);
                }
                push rv, item;
            } else if (tc == NT_STRING) {
                if (!item.val()) {
                    throw err, sprintf("empty string point id is not allowed for %s in collection %y",
                        operation, collection_name);
                }
                push rv, item;
            } else {
                throw err, sprintf("invalid point id of type %y for %s in collection %y; expected non-negative int "
                    "or non-empty string", item.fullType(), operation, collection_name);
            }
        }
        return rv;
    }

    #! Extracts point IDs from a DataProviderExpression
    /** Only an exact \c id equality (\c ==), \c id membership (\c in), or a single-child \c and wrapping one of
        those is accepted. Any other condition (including compound \c and with additional conditions, a second \c id
        condition, \c or, or an unset \c id) is refused.

        @param exp the expression to extract IDs from; must reference only the \c id field
        @param operation the operation name for error messages

        @return a non-empty list of validated point IDs
    */
    private list<auto> extractIdsFromExpression(hash<DataProviderExpression> exp, string operation) {
        switch (exp.exp) {
            case DP_SEARCH_OP_EQ: {
                if (exp.args.size() == 2
                        && (exp.args[0] instanceof hash<DataProviderFieldReference>)) {
                    hash<DataProviderFieldReference> fref = cast<hash<DataProviderFieldReference>>(exp.args[0]);
                    if (fref.field == "id" && !fref.field_path.val()) {
                        return validatePointIdList(exp.args[1], operation);
                    }
                }
                break;
            }
            case DP_SEARCH_OP_IN: {
                if (exp.args.size() >= 2
                        && (exp.args[0] instanceof hash<DataProviderFieldReference>)) {
                    hash<DataProviderFieldReference> fref = cast<hash<DataProviderFieldReference>>(exp.args[0]);
                    if (fref.field == "id" && !fref.field_path.val()) {
                        list<auto> ids = ();
                        for (int j = 1; j < exp.args.size(); ++j) {
                            if (exp.args[j].typeCode() == NT_LIST) {
                                ids += exp.args[j];
                            } else {
                                push ids, exp.args[j];
                            }
                        }
                        return validatePointIdList(ids, operation);
                    }
                }
                break;
            }
            case DP_OP_AND: {
                # Only an AND wrapping a single ID expression is accepted; compound AND (including extra conditions
                # or a second id condition) is refused so no predicate is silently dropped
                if (exp.args.size() == 1 && (exp.args[0] instanceof hash<DataProviderExpression>)) {
                    return extractIdsFromExpression(cast<hash<DataProviderExpression>>(exp.args[0]), operation);
                }
                break;
            }
        }

        throw "QDRANT-" + operation.upr() + "-ERROR",
            sprintf("where_cond expression must reference only the 'id' field (via '==' or 'in') for %s in "
                "collection %y; got expression: %y", operation, collection_name, exp);
    }

    #! Builds a collection URI with write query parameters (wait, ordering)
    /** @param suffix the path suffix after the collection path
        @param options the options hash (create_options, upsert_options, or search_options)

        @return the complete URI path with query parameters
    */
    private string buildWriteUri(string suffix, *hash<auto> options) {
        string uri = collectionPath(collection_name, suffix);
        list<string> params;
        if (exists options.wait) {
            push params, "wait=" + QdrantDataProviderBase::formatQueryValue(boolean(options.wait));
        }
        if (options.ordering) {
            push params, "ordering=" + options.ordering;
        }
        if (params) {
            uri += "?" + params.join("&");
        }
        return uri;
    }
}
}
