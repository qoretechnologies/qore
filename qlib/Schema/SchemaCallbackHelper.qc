# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SchemaCallbackHelper class definition

/** SchemaCallbackHelper.qc Copyright 2014 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the Schema module
public namespace Schema {

    #! this class provides callback support for schema operations
    class SchemaCallbackHelper {
        public {
            AbstractSchema schema;
            int verbose;
            int change_count = 0;
            int dot_count = 0;
            int error_count = 0;

            list<string> sql_cache = ();

            #! Change map; action code -> count
            hash<string, int> change_map;

            #! Summary map for data changes; upsert action code -> count
            hash<string, int> data_change_map;

            #! Exact table names whose metadata changed
            hash<string, bool> changed_tables = {};

            #! Set to True if only creations / additions were made
            /** If not assigned after a schema alignment action, then no actions were taken
            */
            bool created;

            #! Set to True if the schema was created by this alignment (a first-time install)
            /** Set by @ref Schema::AbstractSchema "AbstractSchema" before the alignment runs; distinct from
                \c created, which is True whenever only additive actions were performed

                @since Schema 1.20
            */
            bool schema_created = False;

            #! The schema version stored in the database before this alignment, if any
            /** Set by @ref Schema::AbstractSchema "AbstractSchema" when the schema already exists; @ref nothing on a
                first-time install or when no version string was stored

                @since Schema 1.20
            */
            *string from_version;

            #! Set to True when this alignment actually updated an existing schema (not a creation or a no-op)
            /** Set by @ref Schema::AbstractSchema "AbstractSchema" after it determines that an existing schema can be
                updated (an upgrade, downgrade, forced re-check, or migration); left @ref False "False" for a
                first-time install, a no-op re-alignment, and a refused downgrade

                @since Schema 1.20
            */
            bool schema_updated = False;

            #! Map of create actions
            const CreateActionMap = {
                AbstractDatabase::AC_Create: True,
                AbstractDatabase::AC_Add: True,
                AbstractDatabase::AC_Insert: True,
            };
        }

        #! creates the callback object from the given arguments
        /** @param sc the Schema::AbstractSchema "AbstractSchema" object for output logging and SQL execution
            @param v the verbosity level; larger numbers mean more output; negative numbers mean no output
        */
        constructor(AbstractSchema sc, int v = 0) {
            schema = sc;
            verbose = v;
        }

        #! Returns information about schema changes made
        hash<SchemaAlignmentInfo> getInfo() {
            return <SchemaAlignmentInfo>{
                "created": created ?? False,
                "num_changes": ((foldl $1 + $2, change_map.iterator()) + (foldl $1 + $2, data_change_map.iterator())) ?? 0,
                "change_map": change_map,
                "data_change_map": data_change_map,
                # the corrected count excludes unchanged DDL objects (change_count already does) and reference data
                # rows that were only verified or unchanged (qore#9427)
                "changes_made": change_count + getDataChangeCount(),
                "schema_created": schema_created,
                "from_version": from_version,
                "schema_updated": schema_updated,
            };
        }

        #! Returns the number of reference data rows actually changed (inserted, updated, or deleted)
        /** Reference data rows reported as \c "verified" (an unconditional upsert that cannot tell whether the row
            changed) or \c "unchanged" are not counted, so that an alignment that changes no data reports no data
            changes (qore#9427)

            @return the number of reference data rows inserted, updated, or deleted

            @since Schema 1.20
        */
        private:internal int getDataChangeCount() {
            int rv = 0;
            map rv += $1.value, (data_change_map ?? {}).pairIterator(),
                $1.key != AbstractTable::UpsertResultMap{AbstractTable::UR_Verified}
                    && $1.key != AbstractTable::UpsertResultMap{AbstractTable::UR_Unchanged};
            return rv;
        }

        #! Returns the exact table names whose metadata changed
        /** @return sorted table names; an empty list means that no table
            metadata change was reported

            @since Schema 1.7
        */
        list<string> getChangedTables() {
            return sort(keys changed_tables);
        }

        #! this is the informational callback method for schema operations
        infoCallback(string str, int ac, *string type, *string name, *string table, *string new_name, *string info) {
            # maintain change map
            ++change_map{AbstractDatabase::ActionMap{ac}};

            if (!exists created) {
                if (CreateActionMap{ac}) {
                    created = True;
                }
            } else if (created && !CreateActionMap{ac}) {
                created = False;
            }

            # verbosity threadhold
            int t = 0;
            if (ac != AbstractDatabase::AC_Unchanged && ac != AbstractDatabase::AC_NotFound) {
                ++change_count;
                if (table.val()) {
                    changed_tables{table} = True;
                } else if (type == "table" && name.val()) {
                    changed_tables{name} = True;
                }
                if (type == "table" && new_name.val()) {
                    changed_tables{new_name} = True;
                }
            } else {
                t = 1;
            }
            if (verbose < 0) {
                return;
            }
            if (verbose > t) {
                if (dot_count) {
                    schema.logProgress("\n");
                    dot_count = 0;
                }
                schema.log("%s %s", t ? "+++" : "***", str);
            } else {
                ++dot_count;
                schema.logProgress(AbstractDatabase::ActionLetterMap{ac});
            }
        }

        #! this is the SQL callback method for schema operations
        sqlCallback(string str) {
            sql_cache += str;
            if (verbose > 1) {
                schema.log("%s", str);
            }
            schema.getDatasource().execRaw(str);
        }

        #! this is the SQL callback method for forced schema operations
        nothing sqlForceCallback(string str) {
            sql_cache += str;
            if (verbose > 1) {
                schema.log("%s", str);
            }
            try {
                schema.getDatabase().tryExecRaw(str);
            } catch (hash<ExceptionInfo> ex) {
                schema.log("%s: %s", get_ex_pos(ex), log_get_masked_exception_summary(ex));
                ++error_count;
            }
        }

        #! this is the SQL callback method for schema drops: each statement is committed on its own
        sqlDropCallback(string str) {
            sqlCallback(str);
            schema.getDatasource().commit();
        }

        #! this is the SQL callback method for forced schema drops: each statement is committed on its own
        nothing sqlForceDropCallback(string str) {
            sqlForceCallback(str);
            schema.getDatasource().commit();
        }

        #! returns a callback option hash usable with @ref sqlutilintro "SqlUtil" schema operations
        hash<auto> getCallbacks(bool force = False) {
            return (
                "info_callback": \infoCallback(),
                "sql_callback": force ? \sqlForceCallback() : \sqlCallback(),
                "sql_callback_executed": True,
            );
        }

        #! returns a callback option hash for a schema drop, which commits each statement on its own
        /** A schema drop in one transaction holds a lock on every object it drops until it commits; on PostgreSQL a
            schema with partitioned tables exceeds the server's lock table that way.  The statements are committed on
            every database: Oracle and MySQL commit each DDL statement anyway, and on databases with transactional DDL
            (PostgreSQL, SQL Server, SQLite, Firebird) a failed drop leaves the objects dropped before it dropped.
        */
        hash<auto> getDropCallbacks(bool force = False) {
            return (
                "info_callback": \infoCallback(),
                "sql_callback": force ? \sqlForceDropCallback() : \sqlDropCallback(),
                "sql_callback_executed": True,
            );
        }
    }
} # namespace Schema
