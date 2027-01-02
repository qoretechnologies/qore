# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore PgVectorRagProvider class definition

/*  PgVectorRagProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace QoreRagUtils {
#! pgvector-backed vector store — uses PostgreSQL with the pgvector extension
/** Wraps any @ref Qore::SQL::AbstractDatasource pointing at a PostgreSQL
    database with the <a href="https://github.com/pgvector/pgvector">pgvector</a>
    extension installed.  Operates on a single table with at least three
    columns: <tt>id</tt> (text PK), <tt>embedding</tt> (<tt>vector(N)</tt>), and <tt>payload</tt>
    (<tt>jsonb</tt>).

    @par Configuration

    Pass a @ref VectorStoreConfig with:

    - \c collection (required) — the table name
    - \c options.datasource (required) — an already-constructed
      @ref Qore::SQL::AbstractDatasource bound to a PostgreSQL database
      with pgvector installed
    - \c options.dimension (optional) — vector dimension; auto-probed from
      the table's <tt>vector_dims(embedding)</tt> on first call if omitted
    - \c options.distance (optional) — distance operator: \c "cosine"
      (default, uses <tt>&lt;=&gt;</tt>), \c "l2" (uses <tt>&lt;-&gt;</tt>), or \c "inner_product"
      (uses <tt>&lt;#&gt;</tt>)

    @par Filter syntax

    @ref search() accepts the provider-neutral \c payload_eq filter and
    translates it to a bound JSONB containment predicate:
    @code{.py}
{"payload_eq": {"group_namespace": 123, "index_id": "log-errors"}}
    @endcode

    Advanced callers can still pass raw SQL with \c where_sql and
    \c where_args; portable and raw predicates are combined with \c AND.
    The \c where_sql fragment must use Qore \c %v bind placeholders (not
    native \c $N), supplied positionally in \c where_args; the raw fragment
    is bound before \c payload_eq so its placeholders keep stable positions.

    @par Example:
    @code{.py}
%requires pgsql
%requires QoreRagUtils

Datasource ds("pgsql:user/pass@dbname%localhost");
PgVectorRagProvider store(<VectorStoreConfig>{
    "backend": "pgvector",
    "collection": "embeddings",
    "options": {"datasource": ds, "dimension": 1536},
});
store.upsert((
    <VectorRecord>{"id": "doc1", "vector": (...), "payload": {"title": "..."}},
));
list<hash<VectorSearchResult>> hits = store.search(query_vec, 10);
    @endcode

    @par Schema bootstrap

    This class does NOT create the table or extension — those are
    operator concerns.  The table must already exist with a schema like:

    @verbatim
CREATE EXTENSION IF NOT EXISTS vector;
CREATE TABLE embeddings (
    id        text PRIMARY KEY,
    embedding vector(1536) NOT NULL,
    payload   jsonb
);
CREATE INDEX ON embeddings USING hnsw (embedding vector_cosine_ops);
    @endverbatim

    The @ref pgsqlsqlutilbaseintro "PgsqlSqlUtilBase" module's
    <tt>vector</tt>, <tt>halfvec</tt>, <tt>sparsevec</tt> column types and the <tt>PgsqlIndex</tt>
    HNSW/IVFFlat method support are available for programmatic schema
    management.
*/
public class PgVectorRagProvider inherits AbstractVectorStore {
    public {
        #! Supported distance operators
        const DistanceOps = {
            "cosine":        "<=>",
            "l2":            "<->",
            "inner_product": "<#>",
        };
    }

    private {
        hash<VectorStoreConfig> config;
        Qore::SQL::AbstractDatasource ds;
        string table_name;
        string distance;
        string distance_op;
        *int cached_dimension;
        Mutex dim_mutex();
    }

    #! Creates a pgvector-backed vector store provider
    /** @param config vector store configuration; \c collection (table name) and
        \c options.datasource must be set; \c options.distance defaults to
        \c "cosine"

        @throw VECTOR-STORE-CONFIG-ERROR if \c collection or \c options.datasource
        is missing, or \c options.distance is not a supported distance metric
    */
    constructor(hash<VectorStoreConfig> config) {
        # a subclass that sandboxed code declares runs SQL of its own as the library's: refused to code whose sandbox
        # refuses SQL text, as SqlUtil's sqlutil_check_sql_object_class() does (this module does not load SqlUtil;
        # qore#9135)
        if (SandboxManager::isFromSandboxedProgram(self) && !SandboxManager::isCallerRawSqlAllowed()) {
            throw "DB-SANDBOX-ERROR", sprintf("code whose sandbox refuses SQL text cannot create an object of class "
                "%y, which code that a sandbox governs declares: the library runs the SQL that the methods of its "
                "objects write as its own (SandboxManager::setRawSqlAllowed()); create an object of a class of the "
                "library",
                self.className());
        }
        self.config = config;

        if (!config.collection.val()) {
            throw "VECTOR-STORE-CONFIG-ERROR",
                "PgVectorRagProvider requires 'collection' (table name) in VectorStoreConfig";
        }
        table_name = config.collection;

        # Require a pre-constructed Datasource; opening one here would
        # need a hard SqlUtil dependency that QoreRagUtils does not carry
        if (!config.options.datasource) {
            throw "VECTOR-STORE-CONFIG-ERROR",
                "PgVectorRagProvider requires 'options.datasource' "
                "(an AbstractDatasource bound to a PostgreSQL database "
                "with pgvector installed)";
        }
        ds = config.options.datasource;

        distance = config.options.distance ?? "cosine";
        # a name that is not valid in its encoding is no distance: looking it up would raise
        # ENCODING-CONVERSION-ERROR for a UTF-16 string with a lone surrogate, and "%y" would write the bytes of an
        # invalid UTF-8 string
        bool valid_distance = distance.isEncodingValid();
        *string op = valid_distance ? DistanceOps{distance} : NOTHING;
        if (!op) {
            throw "VECTOR-STORE-CONFIG-ERROR",
                sprintf("PgVectorRagProvider 'options.distance' must be one of %y, got %s",
                    keys DistanceOps, valid_distance ? sprintf("%y", distance)
                        : "a string that is not valid in its encoding");
        }
        distance_op = op;

        if (exists config.options.dimension) {
            cached_dimension = config.options.dimension;
        }
    }

    upsert(list<hash<VectorRecord>> records) {
        if (!records) {
            return;
        }
        # ON CONFLICT (id) DO UPDATE for each record; pgvector vector literal
        # is '[a,b,c]'::vector
        string upsert_sql = sprintf(
            "INSERT INTO %s (id, embedding, payload) VALUES (%%v, %%v::vector, %%v::jsonb) "
            "ON CONFLICT (id) DO UPDATE SET "
            "embedding = EXCLUDED.embedding, payload = EXCLUDED.payload",
            quoteIdent(table_name));

        on_error ds.rollback();
        on_success ds.commit();

        foreach hash<VectorRecord> rec in (records) {
            string vec_lit = formatVectorLiteral(rec.vector);
            string payload_json = rec.payload
                ? call_function_args("make_json", (rec.payload,))
                : "{}";
            ds.exec(upsert_sql, rec.id, vec_lit, payload_json);
            if (!exists cached_dimension) {
                cached_dimension = rec.vector.size();
            }
        }
    }

    deleteByIds(list<string> ids) {
        if (!ids) {
            return;
        }
        string sql = sprintf("DELETE FROM %s WHERE id = ANY(%%v::text[])",
            quoteIdent(table_name));
        on_error ds.rollback();
        on_success ds.commit();
        ds.exec(sql, ids);
    }

    list<hash<VectorSearchResult>> search(list<float> query_vector, int k,
            *hash<auto> filter) {
        # the SQL text of code whose sandbox refuses SQL text (qore#9135)
        if (filter.where_sql && !SandboxManager::isCallerRawSqlAllowed()) {
            PgVectorRagProvider::checkCallerSql(SandboxManager::getImmediateCaller());
        }
        string vec_lit = formatVectorLiteral(query_vector);
        # SELECT id, payload, embedding <distance_op> $1::vector AS dist
        # FROM <table> [WHERE filter] ORDER BY dist LIMIT $2
        string sql = sprintf(
            "SELECT id, payload, embedding %s %%v::vector AS dist FROM %s",
            distance_op, quoteIdent(table_name));
        list<auto> bind_args = (vec_lit,);
        if (filter) {
            sql += buildWhere(filter, \bind_args);
        }
        sql += sprintf(" ORDER BY dist LIMIT %d", k);

        *hash<auto> rows = ds.vselect(sql, bind_args);
        list<hash<VectorSearchResult>> result = ();
        if (!rows) {
            return result;
        }
        int n = rows.id.size();
        for (int i = 0; i < n; ++i) {
            auto payload = rows.payload[i];
            *hash<auto> typed_payload;
            if (payload.typeCode() == NT_STRING) {
                try {
                    typed_payload = call_function_args("parse_json", (payload,));
                } catch (hash<ExceptionInfo> ex) {
                    typed_payload = {"raw": payload};
                }
            } else if (payload.typeCode() == NT_HASH) {
                typed_payload = payload;
            }
            push result, <VectorSearchResult>{
                "id": rows.id[i].toString(),
                "score": distanceToScore(rows.dist[i].toFloat()),
                "payload": typed_payload,
            };
        }
        return result;
    }

    string getCollection() {
        return table_name;
    }

    #! Counts the rows whose payload matches the filter
    /** @param filter optional filter; \c payload_eq and \c where_sql as for search()

        @return the number of matching rows
    */
    int countByFilter(*hash<auto> filter) {
        # the SQL text of code whose sandbox refuses SQL text (qore#9135)
        if (filter.where_sql && !SandboxManager::isCallerRawSqlAllowed()) {
            PgVectorRagProvider::checkCallerSql(SandboxManager::getImmediateCaller());
        }
        list<auto> bind_args = ();
        string sql = sprintf("SELECT count(*) AS cnt FROM %s", quoteIdent(table_name));
        if (filter) {
            sql += buildWhere(filter, \bind_args);
        }
        return ds.vselectRow(sql, bind_args).cnt.toInt();
    }

    #! Deletes the rows whose payload matches the filter
    /** @param filter the filter; \c payload_eq and \c where_sql as for search()

        @return the number of rows removed

        @throw VECTOR-STORE-FILTER-ERROR the filter is empty or has no \c payload_eq or \c where_sql criteria
    */
    int deleteByFilter(hash<auto> filter) {
        # the SQL text of code whose sandbox refuses SQL text (qore#9135)
        if (filter.where_sql && !SandboxManager::isCallerRawSqlAllowed()) {
            PgVectorRagProvider::checkCallerSql(SandboxManager::getImmediateCaller());
        }
        list<auto> bind_args = ();
        string clause = buildWhere(filter, \bind_args);
        AbstractVectorStore::requireFilterCriteria(clause.val());
        string sql = sprintf("DELETE FROM %s%s", quoteIdent(table_name), clause);
        on_error ds.rollback();
        on_success ds.commit();
        return ds.vexec(sql, bind_args).toInt();
    }

    #! Summarizes the rows by the distinct values of a payload key
    /** Groups in SQL: <tt>SELECT (payload -&gt; field)::text, count(*) ... GROUP BY 1</tt>, with
        <tt>max(payload -&gt;&gt; timestamp_field)</tt> when a timestamp key is requested.

        @param field the top-level payload key to group by
        @param filter optional filter; \c payload_eq and \c where_sql as for search()
        @param timestamp_field optional top-level payload key holding an ISO 8601 string; its maximum per group is
            the group's \c last_write (ISO 8601 strings in the same format order chronologically)

        @return the groups ordered by descending count and then by value
    */
    list<hash<VectorFieldSummary>> summarizeBy(string field, *hash<auto> filter, *string timestamp_field) {
        # the SQL text of code whose sandbox refuses SQL text (qore#9135)
        if (filter.where_sql && !SandboxManager::isCallerRawSqlAllowed()) {
            PgVectorRagProvider::checkCallerSql(SandboxManager::getImmediateCaller());
        }
        list<auto> bind_args = (field,);
        string sql = "SELECT (payload -> %v::text)::text AS val, count(*) AS cnt";
        if (timestamp_field) {
            sql += ", max(payload ->> %v::text) AS last_write";
            push bind_args, timestamp_field;
        }
        sql += sprintf(" FROM %s", quoteIdent(table_name));
        if (filter) {
            sql += buildWhere(filter, \bind_args);
        }
        sql += " GROUP BY 1";

        list<hash<VectorFieldSummary>> groups = ();
        *hash<auto> rows = ds.vselect(sql, bind_args);
        if (!rows) {
            return groups;
        }
        int n = rows.cnt.size();
        for (int i = 0; i < n; ++i) {
            auto value;
            # a record without the key gives SQL NULL, which is not NOTHING
            if (rows.val[i].typeCode() == NT_STRING) {
                value = call_function_args("parse_json", (rows.val[i],));
            }
            *date ts;
            if (timestamp_field && rows.last_write[i].typeCode() == NT_STRING) {
                try {
                    ts = date(rows.last_write[i]);
                } catch () {
                }
            }
            push groups, <VectorFieldSummary>{
                "value": value,
                "count": rows.cnt[i].toInt(),
                "last_write": ts,
            };
        }
        return AbstractVectorStore::sortSummary(groups);
    }


    int getDimension() {
        if (exists cached_dimension) {
            return cached_dimension;
        }
        dim_mutex.lock();
        on_exit dim_mutex.unlock();
        if (exists cached_dimension) {
            return cached_dimension;
        }
        # probe a single row
        string sql = sprintf(
            "SELECT vector_dims(embedding) AS dim FROM %s LIMIT 1",
            quoteIdent(table_name));
        *hash<auto> row = ds.selectRow(sql);
        if (exists row.dim) {
            cached_dimension = row.dim.toInt();
            return cached_dimension;
        }
        return -1;
    }

    private:internal {
        #! The program of the code that created the provider (qore#7945)
        /** A copy keeps the owner of the provider that it copies, and a deserialized provider is owned by the code that
            deserializes it; lending the provider lends its connection and credentials with it (see
            @ref sandbox_lent_ownership), except to code that is restricted from database access, which gets the
            datasource only of a provider that it created (see getDatasource())
        */
        transient *int secret_owner = SandboxManager::getCallerProgramId();
    }

    #! Returns the underlying datasource — useful for cleanup or schema operations
    /** The code that holds the provider gets its datasource, whether it created the provider or the host lent it to it
        (see @ref sandbox_lent_ownership).  Code that is restricted from database access
        (@ref Qore::PO_NO_DATABASE "PO_NO_DATABASE") gets the datasource only of a provider that it created; the code of
        a library module that acts for its caller gets it, as for
        @ref SqlUtil::AbstractSqlUtilBase::getDatasource() "AbstractSqlUtilBase::getDatasource()"

        @return the underlying datasource

        @throw PERMISSION-DENIED the calling code is restricted from database access, did not create this provider
        and is not library code
    */
    Qore::SQL::AbstractDatasource getDatasource() {
        # the functional domain, as SqlUtil's sqlutil_check_database_restricted_access() decides it (this module does
        # not load SqlUtil); the immediate caller is read in this method, as the check needs the frame of its caller
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
            if ((!caller || !caller.library || caller.restricted)
                && (!secret_owner || SandboxManager::getCallerProgramId() != secret_owner)) {
                throw "PERMISSION-DENIED", "code that is restricted from database access cannot take the datasource of "
                    "an object that it did not create";
            }
        }
        return ds;
    }

    #! Converts pgvector distance to a similarity-style score (higher = better)
    /** Cosine distance: 1 - dist; L2 distance: -dist (lower = closer);
        inner product: -dist (pgvector returns negative inner product so flipping
        gives the actual dot product).
    */
    private float distanceToScore(float dist) {
        switch (distance) {
            case "cosine":
                return 1.0 - dist;
            case "inner_product":
                return -dist;
            default:
                # l2 — return negative distance so larger = closer
                return -dist;
        }
    }

    #! Formats a vector as pgvector's '[a,b,c]' literal
    private string formatVectorLiteral(list<float> vec) {
        list<string> parts = ();
        foreach float v in (vec) {
            push parts, sprintf("%g", v);
        }
        return "[" + (foldl $1 + "," + $2, parts) + "]";
    }

    #! Refuses the \c where_sql filter of code whose sandbox refuses SQL text (qore#9135)
    /** The filter is SQL text that the database runs as it is; the code of a library module that gives it decides
        itself (as in @ref SqlUtil::sqlutil_check_caller_sql_text() "sqlutil_check_caller_sql_text()", which this module
        does not load)

        @param caller the immediate caller of the public method, which it reads itself

        @throw DB-SANDBOX-ERROR the immediate caller is not the code of a library module
    */
    private:internal static checkCallerSql(*hash<ImmediateCallerInfo> caller) {
        if (caller && caller.library && !caller.restricted) {
            return;
        }
        throw "DB-SANDBOX-ERROR", "code whose sandbox refuses SQL text cannot give the \"where_sql\" filter: it is SQL "
            "text, which the database runs as it is (SandboxManager::setRawSqlAllowed())";
    }

    #! Builds the WHERE clause (with its leading space) for a filter, appending its binds
    /** \c where_sql is bound first, then \c payload_eq, so the placeholders keep stable positions

        @return the clause, or an empty string if the filter has no criteria
    */
    private:internal string buildWhere(hash<auto> filter, reference<list<auto>> bind_args) {
        list<string> where_clauses = ();
        if (filter.where_sql.typeCode() == NT_STRING && filter.where_sql.val()) {
            # Pass-through raw WHERE fragment for users who want full SQL
            # filter expressivity; placeholders use Qore `%v` binds supplied
            # positionally in the `where_args` list
            push where_clauses, "(" + filter.where_sql + ")";
            if (filter.where_args && filter.where_args.typeCode() == NT_LIST) {
                bind_args += filter.where_args;
            }
        }
        if (filter.payload_eq && filter.payload_eq.typeCode() == NT_HASH && filter.payload_eq.size()) {
            push where_clauses, "payload @> %v::jsonb";
            push bind_args, call_function_args("make_json", (filter.payload_eq,));
        }
        return where_clauses ? " WHERE " + where_clauses.join(" AND ") : "";
    }

    #! Wraps an identifier in double quotes, escaping any embedded quotes
    private:internal string quoteIdent(string ident) {
        string esc = ident;
        esc =~ s/"/""/g;
        return "\"" + esc + "\"";
    }
}

#! Factory for @ref PgVectorRagProvider
public class PgVectorRagProviderFactory inherits AbstractVectorStoreFactory {
    string getType() {
        return "pgvector";
    }

    string getDisplayName() {
        return "PostgreSQL pgvector vector store";
    }

    AbstractVectorStore create(hash<VectorStoreConfig> config) {
        return new PgVectorRagProvider(config);
    }
}
}
