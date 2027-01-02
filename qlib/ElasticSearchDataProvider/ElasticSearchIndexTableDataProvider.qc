# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ElasticSearchDataProvider module definition

/* ElasticSearchIndexTableDataProvider.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ElasticSearchDataProvider module
public namespace ElasticSearchDataProvider {
#! This class exposes ElasticSearch indices as record-based data providers
/** The record type is made up of the document attributes plus the following read-only fields:
    - \c _id: the document ID which functions as the data provider record ID
    - \c _score: the score returned from searches

    Note that "where hashes" for updates and deletes accept a single field, \c _id, to identify the single document
    (data provider record) to be updated or deleted.

    Searches are performed with \c match logic; for more flexible searching, use the index search API data provider
    found at \c index/search
*/
public class ElasticSearchIndexTableDataProvider inherits ElasticSearchDataProviderBase {
    public {
        #! Current index name
        string name;

        #! Index hash
        hash<auto> index;

        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "desc": "ElasticSearch index table data provider; provdes table-like access to an ElasticSearch index; "
                "fields returned in searches are document properties, plus the special `_id` (document ID) and "
                "`_score` (query match score) values, which are read-only.\n\n"
                "Updating and deleting can be performed, but the 'where clause hash` must contain only a single "
                "`_id` key to identify the document by its ID.\n\n"
                "Searches read all pages by default, requesting an exact count and up to 1000 hits per request. "
                "This can cost extra server time and requests. Set `limit` to cap the result count. Fetch the "
                "next page within one minute or the scroll can expire. Releasing the iterator early asks the "
                "server to close the scroll.\n\n"
                "Searches are performed with `match`; for more flexible searching, use the index search API data "
                "provider, `index/search`",
            "type": "ElasticSearchIndexTableDataProvider",
            "constructor_options": ElasticSearchDataProvider::ConstructorOptions,
            "has_record": True,
            "supports_read": True,
            "supports_native_search": True,
            "supports_update": True,
            "supports_delete": True,
            "supports_create": True,
            "supports_upsert": True,
            "supports_bulk_create": True,
            "supports_bulk_upsert": True,
            "create_options": {
                "if_seq_no": <DataProviderOptionInfo>{
                    "display_name": "Only if sequence",
                    "short_desc": "Only perform the operation if the document has this sequence number",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "Only perform the operation if the document has this sequence number",
                },
                "if_primary_term": <DataProviderOptionInfo>{
                    "display_name": "Only if primary term",
                    "short_desc": "Only perform the operation if the document has this primary term",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "Only perform the operation if the document has this primary term",
                },
                "op_type": <DataProviderOptionInfo>{
                    "display_name": "Create operation type",
                    "short_desc": "Create or index the document",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Controls whether creating a document with an explicit `_id` fails if it already exists "
                        "(`create`) or overwrites it (`index`). Valid values: `create`, `index`. When `_id` is "
                        "specified, it defaults to `create` (using `<index>/_create/<id>` and raising "
                        "`DUPLICATE-RECORD` on HTTP 409); set to `index` to overwrite an existing document with the "
                        "same `_id`",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "index",
                            "desc": "Index the document",
                        },
                        <AllowedValueInfo>{
                            "value": "create",
                            "desc": "Create the document",
                        },
                    ),
                },
                "pipeline": <DataProviderOptionInfo>{
                    "display_name": "Pipeline",
                    "short_desc": "ID of the pipeline to use to preprocess incoming documents",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "ID of the pipeline to use to preprocess incoming documents. If the index has a default "
                        "ingest pipeline specified, then setting the value to _none disables the default ingest pipeline "
                        "for this request. If a final pipeline is configured it will always run, regardless of the value "
                        "of this parameter",
                },
                "refresh": <DataProviderOptionInfo>{
                    "display_name": "Refresh shards",
                    "short_desc": "Indicates if shards should be refreshed after this operation",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "If `true`, Elasticsearch refreshes the affected shards to make this operation visible to "
                        "search, if `wait_for` then wait for a refresh to make this operation visible to search, if "
                        "`false` do nothing with refreshes. Valid values: `true`, `false`, `wait_for`",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "true",
                            "desc": "Refresh shards to make this operation visible to searches",
                        },
                        <AllowedValueInfo>{
                            "value": "false",
                            "desc": "Do nothing with refreshes",
                        },
                        <AllowedValueInfo>{
                            "value": "wait_for",
                            "desc": "Wait for a refresh to make this operation visible to searches",
                        },
                    ),
                },
                "routing": <DataProviderOptionInfo>{
                    "display_name": "Shard routing",
                    "short_desc": "Custom value used to route operations to a specific shard",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Custom value used to route operations to a specific shard",
                },
                "timeout": <DataProviderOptionInfo>{
                    "display_name": "Response timeout",
                    "short_desc": "Period to wait for a response",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Period to wait for a response (ex: `1m`). If no response is received before the "
                        "timeout expires, the request fails and returns an error",
                },
                "version": <DataProviderOptionInfo>{
                    "display_name": "Version control",
                    "short_desc": "Explicit version number for concurrency control",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "Explicit version number for concurrency control. The specified version must match the "
                        "current version of the document for the request to succeed",
                },
                "version_type": <DataProviderOptionInfo>{
                    "display_name": "Version type",
                    "short_desc": "Specific version type",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Specific version type: `external`, `external_gte`",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "external",
                            "desc": "external",
                        },
                        <AllowedValueInfo>{
                            "value": "external_gte",
                            "desc": "external_gte",
                        },
                    ),
                },
                "wait_for_active_shards": <DataProviderOptionInfo>{
                    "display_name": "Wait for active shards",
                    "short_desc": "The number of shard copies that must be active before proceeding",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "The number of shard copies that must be active before proceeding with the operation. Set to "
                        "`all` or any positive integer up to the total number of shards in the index (number_of_replicas+1)",
                },
                "require_alias": <DataProviderOptionInfo>{
                    "display_name": "Require alias",
                    "short_desc": "If true, the destination must be an index alias",
                    "type": SoftBoolDataProviderStringType,
                    "desc": "If `true`, the destination must be an index alias",
                },
            },
            "search_options": GenericRecordSearchOptions{"requires_result", "max_records", "limit"} + {
                "if_seq_no": <DataProviderOptionInfo>{
                    "display_name": "Only if sequence",
                    "short_desc": "Only perform the operation if the document has this sequence number",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "Only perform the operation if the document has this sequence number\n"
                        "(update only)",
                },
                "if_primary_term": <DataProviderOptionInfo>{
                    "display_name": "Only if primary term",
                    "short_desc": "Only perform the operation if the document has this primary term",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "Only perform the operation if the document has this primary term\n"
                        "(update only)",
                },
                "lang": <DataProviderOptionInfo>{
                    "display_name": "Script language",
                    "short_desc": "The script language",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "The script language\n"
                        "(update only)",
                },
                "operator": <DataProviderOptionInfo>{
                    "display_name": "Boolean operator",
                    "short_desc": "And or Or logic for searches",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Boolean logic used to interpret text in the query value. Valid values are:\n"
                        "- `or` (Default): For example, a query value of `capital of Hungary` is interpreted as "
                            "`capital OR of OR Hungary`\n"
                        "- `and`: For example, a query value of `capital of Hungary` is interpreted as "
                            "`capital AND of AND Hungary`\n"
                        "(search only)",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "or",
                            "desc": "Or logic - any terms match (default)",
                        },
                        <AllowedValueInfo>{
                            "value": "and",
                            "desc": "And logic - all terms must match",
                        }
                    ),
                },
                "require_alias": <DataProviderOptionInfo>{
                    "display_name": "Require alias",
                    "short_desc": "If true the destination must be an index alias",
                    "type": SoftBoolDataProviderStringType,
                    "desc": "If `true`, the destination must be an index alias\n"
                        "(update only)",
                },
                "refresh": <DataProviderOptionInfo>{
                    "display_name": "Refresh shards",
                    "short_desc": "Indicates if shards should be refreshed after this operation",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "If `true`, Elasticsearch refreshes the affected shards to make this operation visible to "
                        "search, if `wait_for` then wait for a refresh to make this operation visible to search, if "
                        "`false` do nothing with refreshes. Valid values: `true`, `false`, `wait_for`",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "true",
                            "desc": "Refresh shards to make this operation visible to searches",
                        },
                        <AllowedValueInfo>{
                            "value": "false",
                            "desc": "Do nothing with refreshes",
                        },
                        <AllowedValueInfo>{
                            "value": "wait_for",
                            "desc": "Wait for a refresh to make this operation visible to searches",
                        },
                    ),
                },
                "retry_on_conflict": <DataProviderOptionInfo>{
                    "display_name": "Conflict retries",
                    "short_desc": "How many retries should be made after a conflict?",
                    "type": AbstractDataProviderTypeMap."int",
                    "desc": "Specify how many times should the operation be retried when a conflict occurs\n"
                        "(update only)",
                },
                "routing": <DataProviderOptionInfo>{
                    "display_name": "Shard routing",
                    "short_desc": "Custom value used to route operations to a specific shard",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Custom value used to route operations to a specific shard\n"
                        "(update only)",
                },
                "_source": <DataProviderOptionInfo>{
                    "display_name": "Source retrieval",
                    "short_desc": "Specify how or if source retrieval should be performed",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Set to `false` to disable source retrieval (default: `true`). You can also specify a "
                        "comma-separated list of the fields you want to retrieve\n"
                        "(update only)",
                },
                "_source_excludes": <DataProviderOptionInfo>{
                    "display_name": "Source excludes",
                    "short_desc": "The source fields to exclude",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Specify the source fields you want to exclude\n"
                        "(update only)",
                },
                "_source_includes": <DataProviderOptionInfo>{
                    "display_name": "Source includes",
                    "short_desc": "The source fields to include",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Specify the source fields you want to include\n"
                        "(update only)",
                },
                "timeout": <DataProviderOptionInfo>{
                    "display_name": "Response timeout",
                    "short_desc": "Period to wait for a response",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Period to wait for a response (ex: `1m` = 1 minute). If no response is received before "
                        "the timeout expires, the request fails and returns an error",
                    "example_value": "1m",
                },
                "version": <DataProviderOptionInfo>{
                    "display_name": "Version number",
                    "short_desc": "Explicit version number for concurrency control",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "Explicit version number for concurrency control",
                },
                "wait_for_active_shards": <DataProviderOptionInfo>{
                    "display_name": "Wait for active shards",
                    "short_desc": "The number of shard copies that must be active before proceeding",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "The number of shard copies that must be active before proceeding with the operation. "
                        "Set to `all` or any positive integer up to the total number of shards in the index "
                        "(number_of_replicas+1)\n"
                        "(update only)",
                },
            },
        };

        #! Provider summary info
        const ProviderSummaryInfo = cast<hash<DataProviderSummaryInfo>>(ProviderInfo{
            AbstractDataProvider::DataProviderSummaryInfoKeys
        });

        #! ElasticSearch property types to data types
        const TypeMap = {
            "binary": AbstractDataProviderTypeMap."base64binary",

            "boolean": AbstractDataProviderTypeMap."boolean",

            "keyword": AbstractDataProviderTypeMap."string",
            "constant_keyword": AbstractDataProviderTypeMap."string",
            "wildcard": AbstractDataProviderTypeMap."string",

            "ip": AbstractDataProviderTypeMap."string",
            "version": AbstractDataProviderTypeMap."string",
            "mumur3": AbstractDataProviderTypeMap."string",

            "text": AbstractDataProviderTypeMap."string",
            "match_only_text": AbstractDataProviderTypeMap."string",

            "byte": AbstractDataProviderTypeMap."int",
            "short": AbstractDataProviderTypeMap."int",
            "integer": AbstractDataProviderTypeMap."int",
            "long": AbstractDataProviderTypeMap."int",

            "unsigned_long": AbstractDataProviderTypeMap."number",

            "date": AbstractDataProviderTypeMap."date",
            # NOTE: lossy conversion here; Qore only supports microsecond resolution
            "date_nanos": AbstractDataProviderTypeMap."date",

            "double": AbstractDataProviderTypeMap."float",
            "float": AbstractDataProviderTypeMap."float",
            "half_float": AbstractDataProviderTypeMap."float",
            "scaled_float": AbstractDataProviderTypeMap."float",

            "object": AbstractDataProviderTypeMap."hash",
            "flattened": AbstractDataProviderTypeMap."hash",

            "nested": AbstractDataProviderTypeMap."list",
        };

        #! Search query options
        const SearchQueryOptions = ("timeout",);
    }

    private {
        #! The record type for the object
        hash<string, AbstractDataField> record_type = {
            "_id": new QoreDataField("_id", "the document ID", AbstractDataProviderTypeMap."softstring"),
            "_score": new QoreDataField("_score", "the score for the match (read-only)",
                AbstractDataProviderTypeMap."float"),
            "_doc_count": new QoreDataField("_doc_count", "the pre-aggregated document count",
                IntOrNothingType),
        };
    }

    #! Creates the object from a REST connection
    constructor(RestClient::AbstractRestClient rest, string name, hash<auto> index)
            : ElasticSearchDataProviderBase (rest) {
        self.name = name;
        self.index = index;
        getRecordInfoIntern();
    }

    #! Returns the data provider name
    string getName() {
        return name;
    }

    #! Returns the data provider description
    *string getDesc() {
        return sprintf("ElasticSearch data provider for index `%s` for `%s`", name, rest.getSafeUrl());
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()

        @see requestSearchRecordsImpl()
    */
    private DataProvider::AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
            *hash<auto> search_options) {
        return new ElasticSearchRecordIterator(rest, name, index, record_type, where_cond, search_options);
    }

    #! Updates a single document by ID
    /** @param set partial document containing the fields to change
        @param where_cond must contain only <tt>_id</tt>, a nonempty string
        @param search_options recognized options are sent as query parameters

        @return 1 on success

        @throw ELASTICSEARCH-UPDATE-ERROR the condition does not identify a document by ID alone
        @throw PATH-ERROR the document ID is <tt>.</tt> or <tt>..</tt>
        @throw INVALID-DOCUMENT-FIELD the partial document supplies an ID or read-only metadata
    */
    private int updateRecordsImpl(hash<auto> set, *hash<auto> where_cond, *hash<auto> search_options) {
        hash<auto> prep = SearchIndexBulkUtil::prepareDocumentRecord(set);
        if (exists prep.id) {
            throw "INVALID-DOCUMENT-FIELD", "field \"_id\" is a metadata field and cannot be updated inside a "
                "document body";
        }
        # NOTE: this call will throw an exception if the update operation fails
        rest.restPost(getDocUriPath("_update", where_cond, "update", search_options,
            ElasticSearchDocumentUpdateDataProvider::QueryArgs), {"doc": prep.doc});
        return 1;
    }

    #! Deletes a single document by ID
    /** @param where_cond must contain only <tt>_id</tt>, a nonempty string
        @param search_options recognized options are sent as query parameters

        @return 1 on success

        @throw ELASTICSEARCH-DELETE-ERROR the condition does not identify a document by ID alone
        @throw PATH-ERROR the document ID is <tt>.</tt> or <tt>..</tt>
    */
    private int deleteRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        # NOTE: this call will throw an exception if the delete operation fails
        rest.restDel(getDocUriPath("_doc", where_cond, "delete", search_options,
            ElasticSearchDocumentDeleteDataProvider::QueryArgs));
        return 1;
    }

    #! Writes a single document to the index
    /** @param rec document fields and an optional <tt>_id</tt>. The server assigns an ID if none is supplied.
        @param create_options with an explicit ID, set <tt>op_type</tt> to <tt>index</tt> to allow replacement

        @return the document fields with the resulting <tt>_id</tt>

        @throw INVALID-DOCUMENT-FIELD the record contains read-only metadata
        @throw DUPLICATE-RECORD the server returns HTTP 409 for an explicit ID when replacement is disabled
        @throw PATH-ERROR the supplied ID is empty, <tt>.</tt> or <tt>..</tt>
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        hash<auto> prep = SearchIndexBulkUtil::prepareDocumentRecord(rec);
        *string doc_id = prep.id;
        hash<auto> doc = prep.doc;

        if (exists doc_id) {
            bool allow_overwrite = create_options.op_type == "index";
            string endpoint = allow_overwrite ? "_doc" : "_create";
            string uri = sprintf("%s/%s/%s", getIndexPath(name), endpoint, getPathSegment(doc_id));
            if (create_options) {
                uri = getQueryOptions(uri, create_options - "op_type",
                    ElasticSearchDocumentCreateDataProvider::QueryArgs);
            }
            try {
                string id = rest.restPut(uri, doc).body._id ?? doc_id;
                return {"_id": id} + doc;
            } catch (hash<ExceptionInfo> ex) {
                if (!allow_overwrite && ex.err == "REST-RESPONSE-ERROR" && ex.arg.status_code == 409) {
                    *string reason;
                    if (ex.arg.body.typeCode() == NT_HASH) {
                        reason = ex.arg.body.error.typeCode() == NT_HASH
                            ? ex.arg.body.error.reason
                            : (exists ex.arg.body.error ? string(ex.arg.body.error) : NOTHING);
                    }
                    throw "DUPLICATE-RECORD", sprintf("document with ID %y already exists in index %y%s",
                        doc_id, name, reason.val() ? ": " + reason : ""), ex.arg;
                }
                rethrow;
            }
        }

        string uri = sprintf("%s/_doc", getIndexPath(name));
        if (create_options) {
            uri = getQueryOptions(uri, create_options, ElasticSearchDocumentCreateDataProvider::QueryArgs);
        }

        # NOTE: this call will throw an exception if the create operation fails
        string id = rest.restPost(uri, doc).body._id;
        return {"_id": id} + doc;
    }

    private *hash<auto> createRecordsBulkImpl(hash<auto> recs, *hash<auto> create_options) {
        string action = create_options.op_type ?? (recs.hasKey("_id") ? "create" : "index");
        ElasticSearchBulkOperation op(self, rest, name, action, NOTHING, create_options);
        return op.createBlock(recs);
    }

    private string upsertRecordImpl(hash<auto> rec, *hash<auto> upsert_options) {
        if (!rec) {
            # No ID and no columns. The server assigns a new ID.
            createRecordImpl(rec, NOTHING);
            return UpsertResultInserted;
        }
        return upsertRecordsBulkImpl(AbstractDataProcessor::alignedRecordsToHashList((rec,)), upsert_options)[0];
    }

    private *list<string> upsertRecordsBulkImpl(hash<auto> recs, *hash<auto> upsert_options) {
        ElasticSearchBulkOperation op(self, rest, name, "index", NOTHING, upsert_options);
        return op.upsertBlock(recs);
    }

    #! Returns a bulk insert operation object for this data provider
    /** @param block_size the number of records in a block; the bulk insert operation must be flushed before this
        number of records is processed

        @return a bulk insert operation object for this data provider
    */
    DataProvider::AbstractDataProviderBulkOperation getBulkInserter(*int block_size) {
        return new ElasticSearchBulkOperation(self, rest, name, "index", block_size);
    }

    #! Returns a bulk upsert operation object for this data provider
    /** @param block_size the number of records in a block; the bulk upsert operation must be flushed before this
        number of records is processed

        @return a bulk upsert operation object for this data provider

        @note In ElasticSearch, the bulk action type \c "index" has upsert semantics (create or replace the document
        with the given ID). Therefore this method uses the same \c "index" action type as getBulkInserter(), and both
        methods are functionally equivalent in ElasticSearch.
    */
    DataProvider::AbstractDataProviderBulkOperation getBulkUpserter(*int block_size) {
        return new ElasticSearchBulkOperation(self, rest, name, "index", block_size);
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns a data type for a property
    static DataProvider::AbstractDataProviderType getTypeForProperty(string name, hash<auto> prop) {
        if (prop.properties) {
            HashDataType type();
            map type.addField(new QoreDataField($1.key, NOTHING,
                ElasticSearchIndexTableDataProvider::getTypeForProperty($1.key, $1.value))),
                prop.properties.pairIterator();
            # ElasticSearch objects allow unlisted fields unless dynamic mapping is explicitly "strict"
            if (prop.dynamic !== "strict") {
                type.setDefaultOtherFieldType(AbstractDataProviderTypeMap."auto");
            }
            return type;
        }

        return TypeMap{prop.type} ?? AbstractDataProviderTypeMap."any";
    }

    #! Returns a value as one segment of a URI path
    /** @param value the value, such as the ID of a document

        @return the value encoded for a URI path, so that it is always one segment

        @throw PATH-ERROR the value is empty, \c "." or \c "..", which do not name anything in a path

        @since ElasticSearchDataProvider 1.7
    */
    static string getPathSegment(string value) {
        if (value == "" || value == "." || value == "..") {
            throw "PATH-ERROR", sprintf("%y cannot be used as a name in a request path", value);
        }
        return encode_url(value, True);
    }

    #! Returns the name of an index, or a list of names or patterns, as one segment of a URI path
    /** @param index the name; commas between names and \c "*" in patterns are kept

        @return the name encoded for a URI path

        @throw PATH-ERROR the name is empty, \c "." or \c "..", which do not name anything in a path

        @since ElasticSearchDataProvider 1.7
    */
    static string getIndexPath(string index) {
        return replace(replace(getPathSegment(index), "%2C", ","), "%2A", "*");
    }

    #! Returns a URI path with query options
    static string getQueryOptions(string uri, hash<auto> search_options, list<string> query_args) {
        bool q = uri.find("?") >= 0;
        foreach string arg in (query_args) {
            if (!exists search_options{arg}) {
                continue;
            }
            if (!q) {
                uri += "?";
                q = True;
            } else {
                uri += "&";
            }
            uri += sprintf("%s=%s", arg, encode_url(string(search_options{arg}), True));
        }
        return uri;
    }

    #! Makes sure that the where_cond is only the _id field
    private string getDocUriPath(string uri_str, *hash<auto> where_cond, string action, *hash<auto> search_options,
            *list<string> query_args) {
        if (!where_cond._id.val()) {
            throw "ELASTICSEARCH-" + action.upr() + "-ERROR", sprintf("missing the '_id' field to identify the "
                "document to %s in index %y", action, name);
        }
        if (where_cond._id.typeCode() != NT_STRING) {
            throw "ELASTICSEARCH-" + action.upr() + "-ERROR", sprintf("the '_id' field to identify the document to "
                "%s in index %y must be a string; got type %y instead", action, name, where_cond._id.type());
        }
        if (where_cond.size() > 1) {
            throw "ELASTICSEARCH-" + action.upr() + "-ERROR", sprintf("only one '_id' field can be used to identify "
                "the document to %s in index %y; got %d fields (%y)", action, name, where_cond.size(),
                keys where_cond);
        }
        string rv = sprintf("%s/%s/%s", getIndexPath(name), uri_str, getPathSegment(where_cond._id));
        return search_options && query_args ? getQueryOptions(rv, search_options, query_args) : rv;
    }

    #! Retrieves the record type
    private getRecordInfoIntern() {
        foreach hash<auto> i in (index.mappings.properties.pairIterator()) {
            # skip aliases
            if (i.value.type == "alias") {
                continue;
            }
            record_type{i.key} = new QoreDataField(i.key, NOTHING, getTypeForProperty(i.key, i.value));
        }
    }

    private *hash<string, DataProvider::AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return record_type;
    }
}
}
