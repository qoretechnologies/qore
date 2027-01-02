# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SearchIndexDataProvider classes

/* SearchIndexDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains public definitions in the SearchIndexDataProvider module
public namespace SearchIndexDataProvider {
#! Constructor option definitions for REST-backed search-index providers
/** @param backend_name user-facing backend name used in descriptions
    @return constructor options for a REST-backed search-index provider
*/
public hash<auto> sub getRestConstructorOptions(string backend_name) {
    return {
        "restclient": <DataProviderOptionInfo>{
            "display_name": "REST client",
            "short_desc": sprintf("The REST client for accessing the %s server", backend_name),
            "type": AbstractDataProviderType::get(new Type("AbstractRestClient")),
            "desc": sprintf("The REST client for accessing the %s server; must be an `AbstractRestClient` subclass. "
                "Use `RestClientIo` for async, multiplexed HTTP/1.1/2/3 or `RestClient` for sync HTTP/1.x.",
                backend_name),
        },
        "url": <DataProviderOptionInfo>{
            "display_name": "URL",
            "short_desc": sprintf("The URL to the %s server", backend_name),
            "type": AbstractDataProviderTypeMap."string",
            "desc": sprintf("The URL to the %s REST server; overrides any URL in a REST client object passed as "
                "an option", backend_name),
        },
        "restclient_options": <DataProviderOptionInfo>{
            "display_name": "REST client options",
            "short_desc": "Options to any REST client created",
            "type": AbstractDataProviderTypeMap."*hash",
            "desc": "Options to the `RestClientIo` constructor; only used if a `RestClientIo` object is created "
                "for the request",
            "sensitive_entries": SensitiveOptionEntries::ClientOptionEntries,
        },
    };
}

#! Common REST-backed data provider base class
/** Concrete data-provider modules can inherit this class to share REST client storage and logger propagation. */
public class SearchIndexDataProviderBase inherits DataProvider::AbstractDataProvider {
    private {
        #! The REST client; any @ref RestClient::AbstractRestClient "AbstractRestClient" subclass
        RestClient::AbstractRestClient rest;
    }

    #! Creates the base object without a REST client
    constructor() {
    }

    #! Creates the base object from a REST connection
    /** @param rest REST client to use for backend requests */
    constructor(RestClient::AbstractRestClient rest) {
        self.rest = rest;
    }

    #! Accepts a LoggerInterface object for logging or clears it
    /** @param logger logger to use, or @ref NOTHING to clear the logger */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }
}

#! Common REST client helper methods for search-index providers
public class SearchIndexRestUtil {
    #! Creates or adapts a REST client from constructor options
    /** @param options constructor options with <tt>restclient</tt>, <tt>url</tt>, or <tt>restclient_options</tt>
        @param backend_name user-facing backend name used in validation errors
        @return REST client for backend requests
        @throw CONSTRUCTOR-ERROR no REST connection information is provided
    */
    static public RestClient::AbstractRestClient getRestConnection(*hash<auto> options, string backend_name) {
        RestClient::AbstractRestClient rest;
        if (options.restclient) {
            rest = options.restclient;
            if (options.url) {
                rest = rest.copyWithUrl(options.url);
            }
        } else {
            if (!options.url && !options.restclient_options) {
                throw "CONSTRUCTOR-ERROR", sprintf("no 'restclient', 'url', or 'restclient_options' option passed; "
                    "cannot create REST client to %s instance without a URL", backend_name);
            }

            hash<auto> opts;
            opts += options.restclient_options;
            if (options.url) {
                opts.url = options.url;
            }
            rest = new RestClientIo(opts);
        }
        return rest;
    }

    #! Moves selected request fields into URI query parameters
    /** @param uri base URI
        @param req request hash reference; consumed query fields are removed
        @param query_args list of query argument names; a <tt>_query</tt> suffix is stripped from emitted parameter names
        @return URI with encoded query parameters appended
    */
    static public string moveQueryOptions(string uri, reference<hash<auto>> req, list<string> query_args) {
        bool q = uri.find("?") >= 0;
        foreach string arg in (query_args) {
            if (!exists req{arg}) {
                continue;
            }
            uri += q ? "&" : "?";
            q = True;

            string query_arg = arg;
            if (query_arg =~ /_query$/) {
                query_arg =~ s/_query$//;
            }
            uri += sprintf("%s=%s", query_arg, encode_url(string(remove req{arg}), True));
        }
        return uri;
    }
}

#! Boolean string type for REST query parameters
public class SearchIndexSoftBoolStringType inherits Qore::Reflection::Type {
    #! Creates the object
    constructor() : Type("*softstring") {
    }

    #! Returns the coerced REST query value
    /** @param value value to coerce with @ref Qore::parse_boolean() "parse_boolean()"
        @return <tt>"true"</tt> or <tt>"false"</tt>
    */
    auto acceptsValue(auto value) {
        return parse_boolean(value) ? "true" : "false";
    }

    #! Returns the default value
    /** @return <tt>"false"</tt> */
    auto getDefaultValue() {
        return "false";
    }
}

#! Boolean string type instance for REST query parameters
public const Qore::Reflection::Type SoftBoolStringType = new SearchIndexSoftBoolStringType();

#! Boolean data provider string type for REST query parameters
public const AbstractDataProviderType SoftBoolDataProviderStringType = AbstractDataProviderType::get(SoftBoolStringType);

#! Common NDJSON helpers for search-index bulk APIs
public class SearchIndexBulkUtil {
    public {
        #! Read-only document metadata fields that cannot be included inside a document body in OpenSearch or Elasticsearch
        /** Writable metadata fields such as \c _doc_count are intentionally excluded so they are preserved in
            document writes and returned records.  \c _id is handled separately as the document identifier.
        */
        const hash<string, bool> ReadOnlyMetadataFields = {
            "_score": True,
            "_index": True,
            "_type": True,
            "_version": True,
            "_seq_no": True,
            "_primary_term": True,
            "_routing": True,
            "_source": True,
            "_field_names": True,
            "_ignored": True,
            "_meta": True,
            "_size": True,
            "_tier": True,
        };
    }

    #! Separates the document ID and rejects read-only engine metadata fields in a record hash
    /** @param rec input record hash (may include \c _id and writable fields such as \c _doc_count)
        @param error_code exception error code raised if a read-only metadata field is present in \a rec
        @return hash with keys:
        - \c id (*string): stringified \c _id value if present and not @ref nothing
        - \c doc (hash<auto>): document body with \c _id removed and all writable fields (including \c _doc_count)
          preserved

        @throw INVALID-DOCUMENT-FIELD (or \a error_code) if \a rec contains a read-only engine metadata field
    */
    static public hash<auto> prepareDocumentRecord(hash<auto> rec, string error_code = "INVALID-DOCUMENT-FIELD") {
        hash<auto!> doc = {} + rec;
        *auto raw_id = remove doc._id;
        *string doc_id = exists raw_id ? string(raw_id) : NOTHING;
        foreach string key in (keys doc) {
            if (ReadOnlyMetadataFields{key}) {
                throw error_code, sprintf("field %y is a read-only metadata field and cannot be written inside a "
                    "document", key);
            }
        }
        return {
            "id": doc_id,
            "doc": doc,
        };
    }

    #! Formats explicit bulk operation hashes as newline-delimited JSON
    /** @param operations list of operation hashes with <tt>action</tt> and optional document metadata
        @param error_prefix exception code thrown as supplied if validation fails
        @return NDJSON request body
        @throw error_prefix unknown action, an index or create action without a document,
            or an update with neither a document nor a script

        @note Only deletes omit the body. An update requires a document or a script.
    */
    static public string formatOperations(list<hash<auto>> operations, string error_prefix) {
        NdjsonDataProvider::NdjsonStringWriter writer();

        foreach hash<auto> op in (operations) {
            string action = op.action;
            if (action !~ /^(index|create|update|delete)$/) {
                throw error_prefix, sprintf("Invalid action type '%s'; must be one of: index, create, "
                    "update, delete", action);
            }

            # Validate that doc is provided for index/create operations
            if ((action == "index" || action == "create") && !op.doc) {
                throw error_prefix, sprintf("Missing 'doc' field for '%s' operation; a document is "
                    "required for index and create actions", action);
            }
            if (action == "update" && !exists op.doc && !op.script) {
                throw error_prefix, "Missing 'doc' or 'script' field for 'update' operation; an update "
                    "needs one of them";
            }

            # Build action metadata
            hash<auto> action_meta = {};
            if (op._index) {
                action_meta._index = op._index;
            }
            if (op._id) {
                action_meta._id = op._id;
            }
            if (op.routing) {
                action_meta.routing = op.routing;
            }
            if (op.pipeline) {
                action_meta.pipeline = op.pipeline;
            }
            if (op.if_seq_no.typeCode() != NT_NOTHING) {
                action_meta.if_seq_no = op.if_seq_no;
            }
            if (op.if_primary_term.typeCode() != NT_NOTHING) {
                action_meta.if_primary_term = op.if_primary_term;
            }

            # Append action line
            writer.write({action: action_meta});

            # Append the line after the action: every operation but a delete has one, or the API takes the next action
            # for it
            if (action == "update") {
                hash<auto> update_body = {};
                # the API refuses a document with a script, so an empty one is given only without
                if (op.doc || (exists op.doc && !op.script)) {
                    update_body.doc = op.doc;
                }
                # the type of this field gives a text
                if (exists op.doc_as_upsert) {
                    update_body.doc_as_upsert = op.doc_as_upsert === True || op.doc_as_upsert == "true";
                }
                if (op.script) {
                    update_body.script = op.script;
                }
                # a script can fill an empty document
                if (exists op.upsert) {
                    update_body.upsert = op.upsert;
                }
                writer.write(update_body);
            } else if (action != "delete") {
                writer.write(op.doc);
            }
        }

        return writer.getString();
    }

    #! Formats column-oriented record buffers as newline-delimited JSON
    /** @param records column-oriented record buffer from @ref DataProvider::AbstractDataProviderBulkOperation
        @param index target index
        @param action bulk action, normally <tt>index</tt>, <tt>create</tt>, <tt>update</tt>, or <tt>delete</tt>
        @param error_prefix unused
        @param metadata additional per-document concurrency options
        @return NDJSON request body, or an empty string for an empty buffer
        @throw INVALID-DOCUMENT-FIELD a record contains read-only metadata
    */
    static public string formatRecordBuffer(hash<auto> records, string index, string action, string error_prefix,
            *hash<auto> metadata = NOTHING) {
        if (!records) {
            return "";
        }

        auto first = records.firstValue();
        if (!first) {
            return "";
        }

        NdjsonDataProvider::NdjsonStringWriter writer();
        int count = first.lsize();
        for (int i = 0; i < count; ++i) {
            hash<auto> record = map {$1: records{$1}[i]}, keys records;
            hash<auto> prep = SearchIndexBulkUtil::prepareDocumentRecord(record);
            *string doc_id = prep.id;
            hash<auto> doc = prep.doc;

            # the metadata has values of other types, so the hash must not take the type of its first value
            hash<auto!> action_meta = {
                "_index": index,
            };
            if (exists doc_id) {
                action_meta._id = doc_id;
            }

            if (metadata) {
                action_meta += metadata;
            }
            writer.write({action: action_meta});

            if (action != "delete") {
                if (action == "update") {
                    writer.write({"doc": doc});
                } else {
                    writer.write(doc);
                }
            }
        }

        return writer.getString();
    }
}

#! Shared buffered index writes for ElasticSearch and OpenSearch
/** A failed block may already have written some documents. Discard it on failure so a subsequent flush
    cannot submit those documents again with new IDs. Callers must inspect the failure before retrying.
*/
public class SearchIndexBulkOperation inherits DataProvider::AbstractDataProviderBulkOperation {
    private {
        RestClient::AbstractRestClient rest;
        string index;
        string action;
        string error_code;
        string uri = "_bulk";
        hash<auto> metadata;
        # Only direct calls need to retain results across blocks.
        *list<auto> results;
    }

    constructor(AbstractDataProvider provider, RestClient::AbstractRestClient rest, string index, string action,
            *int block_size, *hash<auto> options, string error_code)
            : AbstractDataProviderBulkOperation(provider, action, block_size ?? DefaultBlockSize) {
        self.rest = rest;
        self.index = index;
        self.action = action;
        self.error_code = error_code;
        list<string> params;
        foreach string key in ("pipeline", "routing", "refresh", "timeout", "wait_for_active_shards", "require_alias") {
            if (exists options{key}) {
                push params, key + "=" + encode_url(string(options{key}), True);
            }
        }
        if (params) {
            uri += "?" + params.join("&");
        }
        metadata = options{("if_seq_no", "if_primary_term", "version", "version_type")} ?? {};
    }

    #! Returns the input columns with the IDs assigned by the index, in request order
    hash<auto> createBlock(hash<auto> records) {
        list<auto> items = writeBlock(records);
        hash<auto!> written = {"_id": (map $1._id, items)};
        foreach string field in (keys records) {
            if (field != "_id") {
                written{field} = records{field}.typeCode() == NT_LIST ? records{field}
                    : AbstractDataProcessor::repeatValue(records{field}, items.size());
            }
        }
        return written;
    }

    #! Returns one result for each index operation in request order
    list<string> upsertBlock(hash<auto> records) {
        return map $1.result == "created" ? UpsertResultInserted
            : ($1.result == "updated" ? UpsertResultUpdated : UpsertResultVerified), writeBlock(records);
    }

    private list<auto> writeBlock(hash<auto> records) {
        results = ();
        on_exit remove results;
        queueData(records);
        flush();
        return results;
    }

    private bool groupByFieldSet() {
        return action == "index" || action == "create" || action == "update";
    }

    private flushEmptyRecordsImpl(int count) {
        on_error discard();
        AbstractDataProviderBulkOperation::flushEmptyRecordsImpl(count);
    }

    private flushImpl() {
        on_error discard();
        string ndjson = SearchIndexBulkUtil::formatRecordBuffer(buf, index, action, error_code, metadata);
        if (!ndjson) {
            return;
        }
        *hash<auto> response = rest.restDoRawRequest("POST", uri, ndjson,
            {"Content-Type": "application/x-ndjson"}).body;
        list<hash<auto>> failures;
        int i = 0;
        bool duplicate = False;
        foreach hash<auto> item in (response.items) {
            hash<auto> op_result = item{action} ?? item.firstValue();
            # Deleting an absent document succeeds. A missing index carries an item error.
            bool absent = action == "delete" && op_result.status == 404 && op_result.result == "not_found";
            if (op_result.error || (op_result.status >= 300 && !absent)) {
                if (action == "create" && op_result.status == 409) {
                    duplicate = True;
                }
                push failures, {"index": i, "id": op_result._id, "error_type": op_result.error.type,
                    "reason": op_result.error.reason};
            } else if (exists results) {
                if (!exists op_result._id) {
                    throw error_code, sprintf("missing document ID for bulk result %d", i);
                }
                push results, op_result;
            }
            ++i;
        }
        if (failures) {
            string err = duplicate ? "DUPLICATE-RECORD" : error_code;
            throw err, sprintf("%d of %d operations failed in bulk request", failures.size(), i), failures;
        }
        if (response.errors || (exists results && i != buf_rows)) {
            throw error_code, sprintf("invalid bulk response for %d documents", buf_rows);
        }
    }
}
}
