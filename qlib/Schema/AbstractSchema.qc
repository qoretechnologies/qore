# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractSchema class definition

/* AbstractSchema.qc Copyright 2014 - 2026 Qore Technologies, s.r.o.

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

    #! the AbstractSchema class is a base class to assist with automatic schema management
    /** This class allows the following actions to be performed:
        - schema creation, upgrades, and downgrades (through schema alignment)
        - schema deletion / dropping

        This class does not provide for any intelligence based on the schema template's version
        and a schema version string stored in the schema itself; this is provided instead by the
        @ref Schema::AbstractVersionedSchema "AbstractVersionedSchema" class.

        The following abstract methods must be re-implemented in subclasses to define basic schema attributes:
        - getNameImpl(): returns the schema name
        - getVersionImpl(): returns the schema version

        The following methods should be re-implemented in subclasses to define schema definitions from which DDL will be generated::
        - getTablesImpl(): returns table definitions
        - getSequencesImpl(): returns sequence definitions
        - getTypesImpl(): returns type definitions
        - getFunctionsImpl(): returns function definitions
        - getProceduresImpl(): returns procedure definitions
        - getPackagesImpl(): returns (Oracle) package definitions
        - getMaterializedViewsImpl(): returns materialized view definitions

        The following methods should be re-implemented in subclasses to define schema creation options to affect the generated DDL:
        - getIndexOptionsImpl(): returns index options
        - getColumnOptionsImpl(): returns column options
        - getGenericOptionsImpl(): returns generic options

        The following methods should be re-implemented in subclasses to define schema reference data:
        - getStrictReferenceDataHashImpl(): returns a hash of "strict reference data", describing the only data that can appear in the target table
        - getReferenceDataHashImpl(): returns a hash of "normal reference data", describing data that must appear in the target table, however additional rows are also acceptable
        - getCreateOnlyReferenceDataImpl(): returns a hash of "create-only reference data", describing data that is written to the table when the table is created
        - getInsertOnlyReferenceDataImpl(): returns a hash of "insert-only reference data", describing data that will only be inserted if missing, otherwise existing rows with changed data are left unchanged
    */
    public class AbstractSchema {
        private {
            #! True during an alignment with a negative verbosity level, in which nothing is logged
            bool silent = False;

            #! the name of the schema
            string name;
            #! the version of the schema
            string version;

            #! the schema template, as assembled from method callbacks providing schema element definitions
            hash schema;

            #! index options, as provided by getIndexOptions()
            *hash index_options;
            #! creation options, as provided by getCreationOptions()
            *hash creation_options;
            #! column options, as provided by getColumnOptions()
            *hash column_options;
            #! combined creation and column options
            *hash all_options;

            #! the datasource for the schema
            Qore::SQL::AbstractDatasource ds;
            #! the name of the database driver
            string drv;

            #! the Database object for the schema
            SqlUtil::Database db;

            #! just callback options
            hash pure_callback_opts;
            #! callback options plus all options
            hash callback_opts;

            #! the info callback for schema operations; can be used for explicit logging
            code info_callback;

            #! optional datasource-aware callback for invalidating external table metadata caches
            *code<nothing(Qore::SQL::AbstractDatasource, list<string>)>
                ddl_change_callback;

            #! explicit data tablespace name
            *string data_ts;

            #! explicit index tablespace name
            *string index_ts;
        }

        #! creates the object from the arguments
        /** @param ds the datasource for the schema
            @param dts an optional data tablespace name for the schema
            @param its an optional index tablespace name for the schema
            @param opts options for @ref SqlUtil::Database::constructor()
        */
        constructor(Qore::SQL::AbstractDatasource ds, *string dts, *string its, *hash opts) {
            # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
            SqlUtil::sqlutil_check_sql_object_class(self);
            init(ds, <SchemaOptionInfo>{
                "data_ts": dts,
                "index_ts": its,
                "db_opts": opts,
            });
        }

        #! creates the object from the arguments
        /** @param ds the datasource for the schema
            @param opts options for @ref SqlUtil::Database::constructor()
        */
        constructor(Qore::SQL::AbstractDatasource ds, *hash<SchemaOptionInfo> opts) {
            # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
            SqlUtil::sqlutil_check_sql_object_class(self);
            init(ds, opts);
        }

        #! Protected constructor for subclasses that call init() themselves
        /** @since Schema 1.1
        */
        private constructor() {
            # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
            SqlUtil::sqlutil_check_sql_object_class(self);
        }

        #! returns the name of the schema
        string getName() {
            return getNameImpl();
        }

        #! returns the version of the schema
        string getVersion() {
            return getVersionImpl();
        }

        private:internal {
            # the ID of the Program whose code created the object, which getDatasource() needs (qore#8977)
            transient *int ds_owner = SandboxManager::getCallerProgramId();
        }

        #! returns the datasource used for the schema
        /** @throw PERMISSION-DENIED the calling code is restricted from database access, did not create this object and
            is not library code (see @ref SqlUtil::AbstractSqlUtilBase::getDatasource()
            "AbstractSqlUtilBase::getDatasource()")
        */
        Qore::SQL::AbstractDatasource getDatasource() {
            # the check is in this method itself, as it reads the frame of the method that calls it (qore#8977)
            *int owner = SqlUtil::sqlutil_connection_owner(ds_owner, ds);
            if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
                SqlUtil::sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                    SandboxManager::getCallerProgramId());
            }
            return ds;
        }

        #! returns the @ref SqlUtil::AbstractDatabase "AbstractDatabase" object used for the schema
        SqlUtil::AbstractDatabase getDatabase() {
            return db.getDatabase();
        }

        #! outputs a log message prefixed with the schema name
        /** the log string is output with a following newline, and the terminal I/O is flushed; nothing is output
            during an alignment with a negative verbosity level
        */
        logpf(string fmt, ...) {
            if (silent) {
                return;
            }
            schema_terminal_printf("%s: %s\n", db.getDatasourceDesc(), vsprintf(fmt, argv));
        }

        #! outputs a log message
        /** the log string is output with a following newline, and the terminal I/O is flushed; nothing is output
            during an alignment with a negative verbosity level
        */
        log(string fmt, ...) {
            if (silent) {
                return;
            }
            schema_terminal_printf("%s\n", vsprintf(fmt, argv));
        }

        #! outputs a log message without any newline
        /** the terminal I/O is flushed as well; nothing is output during an alignment with a negative verbosity level
        */
        logProgress(string str, ...) {
            if (silent) {
                return;
            }
            schema_terminal_printf("%s", vsprintf(str, argv));
        }

        #! executes a schema alignment action on the database with the current schema template
        /** this causes the database to be aligned with the schema template, which will result in:
            - the schema being created in an empty schema
            - the schema being upgraded if an older version of the schema exists in the database
            - the schema being downgraded if a newer version of the schema exists in the database

            @param force align even when the stored version matches
            @param verbose the verbosity level; a negative level silences all output of the alignment, also the
            messages of \a do_msgs
            @param do_msgs whether to print progress messages; without them, the default verbosity level (0) prints
            nothing

            @return the number of changes made to the schema

            @throw TRIGGER-ERROR as for @ref SqlUtil::AbstractDatabase::getAlignSql() "AbstractDatabase::getAlignSql()"
            @throw TRIGGER-WHEN-NORMALIZATION-ERROR as for
            @ref SqlUtil::AbstractDatabase::getAlignSql() "AbstractDatabase::getAlignSql()"

            @note if other database objects not belonging to the schema already exist in the given database, they are
            not touched unless explicitly dropped by upgrade or downgrade code in the schema class; note that any
            undefined attributes of tables defined in the schema (columns, indexes, constraints, etc) will be dropped,
            however
        */
        int align(bool force = False, int verbose = 0, bool do_msgs = True) {
            # the SQL source of the schema of code whose sandbox refuses SQL text (qore#9135)
            if (!SandboxManager::isCallerRawSqlAllowed()) {
                checkCallerSqlText(SandboxManager::getImmediateCaller());
            }
            SchemaCallbackHelper sch = alignIntern(force, verbose, do_msgs);
            return sch.change_count + (foldl $1 + $2, sch.data_change_map.iterator());
        }

        #! executes a schema alignment action on the database with the current schema template
        /** this causes the database to be aligned with the schema template, which will result in:
            - the schema being created in an empty schema
            - the schema being upgraded if an older version of the schema exists in the database
            - the schema being downgraded if a newer version of the schema exists in the database

            @param force align even when the stored version matches
            @param verbose the verbosity level; a negative level silences all output of the alignment, also the
            messages of \a do_msgs
            @param do_msgs whether to print progress messages; without them, the default verbosity level (0) prints
            nothing

            @return the SchemaCallbackHelper with information on the changes made

            @note if other database objects not belonging to the schema already exist in the given database, they are
            not touched unless explicitly dropped by upgrade or downgrade code in the schema class; note that any
            undefined attributes of tables defined in the schema (columns, indexes, constraints, etc) will be dropped,
            however
        */
        hash<SchemaAlignmentInfo> alignWithInfo(bool force = False, int verbose = 0, bool do_msgs = True) {
            # the SQL source of the schema of code whose sandbox refuses SQL text (qore#9135)
            if (!SandboxManager::isCallerRawSqlAllowed()) {
                checkCallerSqlText(SandboxManager::getImmediateCaller());
            }
            return alignIntern(force, verbose, do_msgs).getInfo();
        }

        #! Aligns a schema while leaving the transaction under caller control.
        /** @param force align even when the stored version matches
            @param verbose logging verbosity; a negative level silences all output of the alignment, also the messages
            of \a do_msgs
            @param do_msgs whether to print progress messages; without them, the default verbosity level (0) prints
            nothing
            @return the alignment result before the caller commits or rolls back
            @throw SCHEMA-TRANSACTION-ERROR if a DataSchema contains a migration
                action that manages its own transactions
            @throw DBI-ERROR if a database operation fails

            @note The caller must commit or roll back after success or failure.
            Rollback of DDL requires a transactional-DDL database. Custom schema
            hooks and metadata callbacks must also respect caller ownership.
            DataSchema rejects SQL, script, and table-reconciliation migrations
            in this mode because those actions may commit independently.

            @par Example: Preview an inventory schema on PostgreSQL
            @code{.py}
            DataSchema schema(ds, inventory_definition);
            on_exit ds.rollback();
            hash<SchemaAlignmentInfo> preview = schema.alignWithInfoInTransaction(True, -1, False);
            @endcode

            @since Schema 1.9
        */
        hash<SchemaAlignmentInfo> alignWithInfoInTransaction(bool force = False,
                int verbose = 0, bool do_msgs = True) {
            # the SQL source of the schema of code whose sandbox refuses SQL text (qore#9135)
            if (!SandboxManager::isCallerRawSqlAllowed()) {
                checkCallerSqlText(SandboxManager::getImmediateCaller());
            }
            return alignIntern(force, verbose, do_msgs, False).getInfo();
        }

        #! Refuses the SQL source of the schema to code whose sandbox refuses SQL text (qore#9135)
        /** Called by the public alignment methods with their immediate caller, which they read themselves: the source
            of database objects (views, functions, procedures, packages, types, materialized views, triggers and check
            constraints) is SQL text of the code that gives the schema, which the alignment runs as it is; the code of a
            library module that aligns a schema decides itself.  A @ref Schema::DataSchema "DataSchema" is checked as
            a schema at the untrusted access level (see @ref schema_upgrade_access), as its tables with
            \c auto_triggers get triggers that the library writes

            @throw DB-SANDBOX-ERROR the schema gives SQL source and the calling code's sandbox refuses SQL text
        */
        final private:internal checkCallerSqlText(*hash<ImmediateCallerInfo> caller) {
            *string what = (self instanceof DataSchema)
                ? getDataSchemaSqlTextImpl()
                : SqlUtil::sqlutil_description_sql_text(schema, True);
            if (what) {
                SqlUtil::sqlutil_check_caller_sql_text(SandboxManager::getCallerProgramId(), ds, caller, what);
            }
        }

        #! Returns the SQL source of a DataSchema, if any; see checkCallerSqlText()
        private *string getDataSchemaSqlTextImpl() {
            # only a DataSchema, which implements it
            return "a schema";
        }

        #! executes a schema alignment action on the database with the current schema template
        /** this causes the database to be aligned with the schema template, which will result in:
            - the schema being created in an empty schema
            - the schema being upgraded if an older version of the schema exists in the database
            - the schema being downgraded if a newer version of the schema exists in the database

            @return the SchemaCallbackHelper with information on the changes made

            @note if other database objects not belonging to the schema already exist in the given database, they are
            not touched unless explicitly dropped by upgrade or downgrade code in the schema class; note that any
            undefined attributes of tables defined in the schema (columns, indexes, constraints, etc) will be dropped,
            however, except in a table that the schema shares with other schemas (see getSharedTablesImpl()), which is
            created when it does not exist and never aligned when it exists
        */
        private SchemaCallbackHelper alignIntern(bool force = False, int verbose = 0, bool do_msgs = True,
                bool manage_transaction = True) {
            bool old_silent = silent;
            on_exit silent = old_silent;
            silent = isSilent(verbose, do_msgs);

            SchemaCallbackHelper sch(self, silent ? -1 : verbose);

            pure_callback_opts = sch.getCallbacks();
            info_callback = pure_callback_opts.info_callback;
            callback_opts = all_options + pure_callback_opts;

            # the tables that the schema shares with other schemas and that exist in the database are checked before
            # anything else reads them, and are left out of the alignment (qore#9426)
            hash<string, AbstractTable> shared_tables = checkSharedTables();

            bool first_time_install = checkFirstTimeInstall();
            # record whether the schema was created (vs upgraded) for the alignment info hash (qore#9427)
            sch.schema_created = first_time_install;

            *hash<auto> initial_schema_info;

            if (first_time_install) {
                if (do_msgs) {
                    logpf("creating %s schema %s", name, version);
                }
            } else {
                bool can_update = checkUpdateSchema(force, \initial_schema_info);
                # the version stored in the database before the alignment, for the alignment info hash (qore#9427)
                sch.from_version = initial_schema_info.current_version;
                if (!can_update) {
                    return sch;
                }
                # an existing schema is actually being updated (upgrade, downgrade, forced re-check, or migration);
                # this is reached only when can_update is True and the schema is not a first-time install, so it
                # marks a migration-only upgrade (which may make no counted change) as an update (qore#9427)
                sch.schema_updated = True;
                sch.sql_cache = ();
            }

            on_error {
                if (manage_transaction) { ds.rollback(); }
                if (list<string> tables = sch.getChangedTables()) {
                    notifyDdlChangeNoThrow(tables);
                }
                if (manage_transaction && verbose > 0) {
                    logpf("ALIGNMENT ROLLED BACK");
                }
            }
            on_success {
                if (manage_transaction) { ds.commit(); }
                if (list<string> tables = sch.getChangedTables()) {
                    notifyDdlChange(tables);
                }
                if (manage_transaction && verbose > 0) {
                    logpf("COMMITTED ALIGNMENT");
                }
            }

            Tables table_cache();

            # the schema without the existing shared tables, as it is now: the migrations that ran before the
            # alignment (pre_align) can have changed its description
            hash<auto> align_schema = getAlignSchema(shared_tables);

%ifndef QoreDebug
            db.getAlignSql(align_schema, callback_opts + ("force": True), table_cache);
%else
            list<string> al = db.getAlignSql(align_schema, callback_opts + ("force": True), table_cache);

            if (al.size() != sch.sql_cache.size()) {
                if (verbose >= 0) {
                    schema_terminal_printf("callback had %d lines, getAlignSql() had %d lines\n", sch.sql_cache.size(),
                        al.size());
                }

                hash<string, bool> schh;

                # make a hash of the sqlcache
                if (al.size() > sch.sql_cache.size()) {
                    map schh.$1 = True, sch.sql_cache;

                    foreach string sql in (al) {
                        if (!schh{sql} && verbose >= 0) {
                            schema_terminal_printf("MISSING IN CALLBACK %d: %s\n", $#, sql);
                        }
                    }
                } else {
                    map schh.$1 = True, al;

                    foreach string sql in (sch.sql_cache) {
                        if (!schh{sql} && verbose >= 0) {
                            schema_terminal_printf("MISSING IN ALIGN %d: %s\n", $#, sql);
                        }
                    }
                }

                throw "GET-ALIGN-SCHEMA-DEBUG-ERROR", "unexpected result";
            }
%endif

            # the reference data of a shared table is applied to the table in the database (qore#9426)
            foreach hash<auto> i in (shared_tables.pairIterator()) {
                table_cache.add(i.key, i.value);
            }

            if (do_msgs) {
                if (sch.dot_count) {
                    logProgress("\n");
                    sch.dot_count = 0;
                }
                if (sch.change_count) {
                    log("%d change%s made; schema is now at version %s", sch.change_count, sch.change_count == 1 ? "" : "s", version);
                } else {
                    log("no changes made to schema version %s", version);
                }
            }

            doPostAlignment(table_cache, first_time_install, initial_schema_info, verbose);

            *hash<auto> strict_data = getStrictReferenceDataHash();
            *hash<auto> ref_data = getReferenceDataHash();
            *hash<auto> insert_only_data = getInsertOnlyReferenceData();
            *hash<auto> co_data = getCreateOnlyReferenceData();

            if (strict_data || ref_data || co_data || insert_only_data) {
                if (verbose >= 0) {
                    if (verbose != 1) {
                        log("verifying reference data");
                    } else {
                        logProgress("verifying reference data: ");
                    }
                }

                int upsert_strategy = getUpsertStrategy(first_time_install);

                # install "strict reference data", where there can be no other rows in the table
                if (strict_data) {
                    map AbstractSchema::doTable(table_cache{$1.key}, $1.value, upsert_strategy, True, verbose,
                        \sch.data_change_map), strict_data.pairIterator();
                }

                # ensure that "normal" reference data is in place
                if (ref_data) {
                    map AbstractSchema::doTable(table_cache{$1.key}, $1.value, upsert_strategy, False, verbose,
                        \sch.data_change_map), ref_data.pairIterator();
                }

                # do "insert-only" data
                if (insert_only_data) {
                    map AbstractSchema::doTable(table_cache{$1.key}, $1.value, AbstractTable::UpsertInsertOnly, False,
                        verbose, \sch.data_change_map), insert_only_data.pairIterator();
                }

                # do "create only" data
                if (co_data && first_time_install) {
                    map AbstractSchema::doTable(table_cache{$1.key}, $1.value, upsert_strategy, False, verbose,
                        \sch.data_change_map), co_data.pairIterator();
                }

                postDataActions(table_cache, first_time_install, initial_schema_info, verbose);

                if (verbose >= 0) {
                    if (!verbose) {
                        logProgress("\n");
                    }

                    if (!sch.data_change_map) {
                        log("reference data: OK (no changes)");
                    } else {
                        log("reference data: %s", (foldl $1 + ", " + $2, (map sprintf("%s: %d", $1.key, $1.value),
                            sch.data_change_map.pairIterator())));
                    }
                }
            }

            finishAlignment(verbose);
            return sch;
        }

        #! Finalizes bookkeeping after migrations and reference data have succeeded
        private finishAlignment(int verbose) {
        }

        #! Returns the objects owned by this schema for drop
        /** Pass the result to SqlUtil::AbstractDatabase::getDropSchemaSql() to preview a drop or check
            for objects remaining after a drop. The definition covers DDL only. For example, a DataSchema
            removes its version row separately and keeps the generated version table for other owners.

            @return the schema definition used for drop operations
            @since Schema 1.11.0
        */
        hash getDropDefinition() {
            return schema;
        }

        #! Removes bookkeeping kept outside the dropped objects
        private finishDrop() {
        }

        #! Returns True if a table represents an installed schema
        private bool hasInstalledTable(string table_name) {
            return exists db.getTable(table_name);
        }

        #! Checks the tables that the schema shares with other schemas and that exist in the database (qore#9426)
        /** A table that the schema shares with other schemas (see getSharedTablesImpl()) is created when it does not
            exist in the database, and is never aligned when it exists, as the alignment would drop the columns,
            indexes and constraints that the schema does not define, which the other schemas need; an existing shared
            table is checked with checkSharedTableImpl() instead, before the alignment runs any SQL.

            @return the shared tables that exist in the database, keyed by name, which getAlignSchema() leaves out of
            the alignment

            @since Schema 1.13.0
        */
        private hash<string, AbstractTable> checkSharedTables() {
            hash<string, AbstractTable> shared_tables = {};
            foreach string name in (keys getSharedTablesImpl()) {
                if (!schema.tables{name}) {
                    continue;
                }
                *AbstractTable t = db.getTable(name);
                if (!t) {
                    continue;
                }
                checkSharedTableImpl(name, t);
                shared_tables{name} = t;
            }
            return shared_tables;
        }

        #! Returns the schema description to align, without the given shared tables (qore#9426)
        /** Called right before the alignment, after the migrations that run before it, which can change the schema's
            description

            @param shared_tables the shared tables that exist in the database (see checkSharedTables())

            @return the schema description to pass to the alignment

            @since Schema 1.13.0
        */
        private hash<auto> getAlignSchema(hash<string, AbstractTable> shared_tables) {
            hash<auto> align_schema = schema;
            foreach string name in (keys shared_tables) {
                remove align_schema.tables{name};
            }
            return align_schema;
        }

        #! Returns the tables of the schema that it shares with other schemas, if any (qore#9426)
        /** An alignment creates a shared table that does not exist in the database, and never aligns one that exists:
            it checks it with checkSharedTableImpl() instead (see checkSharedTables()).  The default returns
            @ref nothing "nothing": every table belongs to the schema alone.

            @return a hash of the names of the shared tables, or @ref nothing if the schema shares no table

            @since Schema 1.13.0
        */
        private *hash<string, bool> getSharedTablesImpl() {
        }

        #! Checks that a table that the schema shares with other schemas and that exists in the database can be used
        /** An alignment does not align a shared table that exists in the database (see getSharedTablesImpl()): it
            calls this method for it before it runs any SQL, also before it reads the schema's version, so that a table
            that the schema cannot use is refused before the database is changed.  The reference data of the schema
            for the table is applied to the table as it is in the database.  An exception that it raises refuses the
            alignment.  The default does nothing.

            @param name the name of the shared table
            @param t the table in the database

            @since Schema 1.13.0
        */
        private checkSharedTableImpl(string name, AbstractTable t) {
        }

        #! Returns True if an alignment or a drop prints nothing (qore#9428)
        /** A negative verbosity level silences all output; without progress messages (\a do_msgs
            @ref False "False"), the default level (0) prints nothing either, and a higher level prints its output
        */
        private static bool isSilent(int verbose, bool do_msgs) {
            return verbose < 0 || (!do_msgs && verbose == 0);
        }

        #! executes a schema drop operation in the database
        /** Each statement is committed on its own: a table, with the objects that depend on it, is dropped in a
            transaction of its own, and a partitioned table one partition per transaction, so that a schema with
            partitioned tables stays within the database's lock limits.  A failure leaves the objects dropped before it
            dropped.

            @param force drop the schema also when it appears to be empty, and ignore the errors of its statements: a
            statement that fails is logged and counted, and the drop goes on
            @param verbose the verbosity level; a negative level silences all output of the drop, also the messages of
            \a do_msgs
            @param do_msgs whether to print progress messages; without them, the default verbosity level (0) prints
            nothing

            @note with \a do_msgs @ref False "False" at the default verbosity level (0), a forced drop does not print
            the errors of the statements that failed, nor their count, and the method returns no result: a caller that
            needs to know whether a forced drop dropped every object checks the database afterwards, or calls it with
            a verbosity level of 1 or more
        */
        drop(bool force = False, int verbose = 0, bool do_msgs = True) {
            bool old_silent = silent;
            on_exit silent = old_silent;
            silent = isSilent(verbose, do_msgs);

            SchemaCallbackHelper sch(self, silent ? -1 : verbose);

            callback_opts = sch.getDropCallbacks(force);

            if (!checkExistence()) {
                if (!force) {
                    if (do_msgs) {
                        logpf("schema appears to be empty: use -f to force the drop");
                    }
                    return;
                }
                if (do_msgs) {
                    logpf("schema appears to be empty: drop forced");
                }
            } else {
                if (!checkDropSchema(force))
                    return;
                sch.sql_cache = ();
            }

            on_success {
                ds.commit();
                if (list<string> tables = sch.getChangedTables()) {
                    notifyDdlChange(tables);
                }
            }
            on_error {
                ds.rollback();
                if (list<string> tables = sch.getChangedTables()) {
                    notifyDdlChangeNoThrow(tables);
                }
            }

%ifndef QoreDebug
            db.getDropSchemaSql(getDropDefinition(), callback_opts);
%else
            list<auto> al = db.getDropSchemaSql(getDropDefinition(), callback_opts);

            if (al.size() != sch.sql_cache.size()) {
                schema_terminal_printf("ERROR: callback had %d lines, getDropSchemaSql() had %d lines\n",
                    sch.sql_cache.size(), al.size());

                # make a hash of each
                hash<string, bool> schh = map {$1: True}, sch.sql_cache;

                foreach string sql in (al) {
                    if (!schh{sql})
                        schema_terminal_printf("MISSING IN CALLBACK %d: %s\n", $#, sql);
                }
                throw "DROP-SCHEMA-DEBUG-ERROR", "unexpected result";
            }
%endif

            if (!sch.error_count) {
                finishDrop();
            }
            if (do_msgs) {
                if (sch.dot_count)
                    logProgress("\n");
                log("%d object%s dropped (%d error%s); schema has been dropped", sch.change_count,
                    sch.change_count == 1 ? "" : "s", sch.error_count, sch.error_count == 1 ? "" : "s");
            }
        }

        #! returns index options
        /** this function wraps getIndexOptionsImpl() and sets the index tablespace
            name as an index option automatically if set in the constructor() if not
            already set
        */
        *hash<auto> getIndexOptions() {
            *hash h += getIndexOptionsImpl();
            if (index_ts && !h.index_tablespace)
                h.index_tablespace = index_ts;
            return h;
        }

        #! returns schema creation options
        /** this function wraps getGenericOptionsImpl() and getIndexOptionsImpl()
            and sets the data and index tablespace names as creation options
            automatically if set in the constructor() if not already set
        */
        *hash<auto> getCreationOptions() {
            *hash<auto> h = combineOptions(getGenericOptionsImpl(), getIndexOptionsImpl());
            if (data_ts && !h.data_tablespace)
                h.data_tablespace = data_ts;
            if (index_ts && !h.index_tablespace)
                h.index_tablespace = index_ts;
            return h;
        }

        #! returns column options
        /** this function wraps getColumnOptionsImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getColumnOptionsImpl()
        */
        *hash<auto> getColumnOptions() {
            return getColumnOptionsImpl();
        }

        #! returns table definitions
        /** this function wraps getTablesImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getTablesImpl()
        */
        *hash<auto> getTables() {
            return getTablesImpl();
        }

        #! returns sequence definitions
        /** this function wraps getSequencesImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getSequencesImpl()
        */
        *hash<auto> getSequences() {
            return getSequencesImpl();
        }

        #! returns type definitions
        /** this function wraps getTypesImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getTypesImpl()
        */
        *hash<auto> getTypes() {
            return getTypesImpl();
        }

        #! returns function definitions
        /** this function wraps getFunctionsImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getFunctionsImpl()
        */
        *hash<auto> getFunctions() {
            return getFunctionsImpl();
        }

        #! returns stored procedure definitions
        /** this function wraps getProceduresImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getProceduresImpl()
        */
        *hash<auto> getProcedures() {
            return getProceduresImpl();
        }

        #! returns (Oracle) package definitions
        /** this function wraps getPackagesImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getPackagesImpl()
        */
        *hash<auto> getPackages() {
            return getPackagesImpl();
        }

        #! returns materialized view definitions
        /** this function wraps getMaterializedViewsImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getMaterializedViewsImpl()
        */
        *hash<auto> getMaterializedViews() {
            return getMaterializedViewsImpl();
        }

        #! returns view definitions
        /** this function wraps getViewsImpl(); for forwards-compatibility, do not override this method in subclasses,
            instead re-implement getViewsImpl()

            @see @ref SqlUtil::AbstractDatabase::ViewDescriptionOptions "AbstractDatabase::ViewDescriptionOptions"

            @since Schema 1.9.0
        */
        *hash<auto> getViews() {
            return getViewsImpl();
        }

        #! returns a hash of "strict reference data", describing the only data that can appear in the target table
        /** this function wraps getStrictReferenceDataHashImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getStrictReferenceDataHashImpl()
        */
        *hash<auto> getStrictReferenceDataHash() {
            return getStrictReferenceDataHashImpl();
        }

        #! returns a hash of "normal reference data", describing data that must appear in the target table, however additional rows are also acceptable
        /** this function wraps getReferenceDataHashImpl(); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement getReferenceDataHashImpl()
        */
        *hash<auto> getReferenceDataHash() {
            return getReferenceDataHashImpl();
        }

        #! returns a hash of "create-only reference data", describing data that is written to the table when the table is created
        /** this function wraps (); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement ()
        */
        *hash<auto> getCreateOnlyReferenceData() {
            return getCreateOnlyReferenceDataImpl();
        }

        #! returns a hash of "create-only reference data", describing data that will only be inserted if missing, otherwise existing rows with changed data are left unchanged
        /** this function wraps (); for forwards-compatibility, do not override this
            method in subclasses, instead re-implement ()
        */
        *hash<auto> getInsertOnlyReferenceData() {
            return getInsertOnlyReferenceDataImpl();
        }

        #! shared constructor initialization
        private init(Qore::SQL::AbstractDatasource ds, *hash<SchemaOptionInfo> opts) {
            self.ds = ds;
            name = getName();
            version = getVersion();
            data_ts = opts.data_ts;
            index_ts = opts.index_ts;
            ddl_change_callback = opts.ddl_change_callback;

            drv = ds.getDriverName();

            db = new Database(ds, opts.db_opts);

            index_options = getIndexOptions();
            creation_options = getCreationOptions();
            column_options = getColumnOptions();

            all_options = AbstractSchema::combineOptions(creation_options, column_options);

            schema = {
                "tables": getTables(),
                "sequences": getSequences(),
                "types": getTypes(),
                "functions": getFunctions(),
                "procedures": getProcedures(),
                "packages": getPackages(),
                "materialized_views": getMaterializedViews(),
                "views": getViews(),
            };
        }

        #! Notifies an external cache after table metadata can have changed
        /** @param tables affected table names; an empty list means every
            table for the datasource

            @throw SCHEMA-DDL-CHANGE-CALLBACK-ERROR if the callback fails

            @since Schema 1.7
        */
        private notifyDdlChange(list<string> tables) {
            if (!ddl_change_callback) {
                return;
            }
            try {
                ddl_change_callback(ds, tables);
            } catch (hash<ExceptionInfo> ex) {
                throw "SCHEMA-DDL-CHANGE-CALLBACK-ERROR", sprintf(
                    "DDL was applied, but the datasource metadata callback "
                        "failed: %s: %s", ex.err, ex.desc);
            }
        }

        #! Best-effort cache invalidation that preserves an active exception
        private notifyDdlChangeNoThrow(list<string> tables) {
            if (!ddl_change_callback) {
                return;
            }
            try {
                ddl_change_callback(ds, tables);
            } catch (hash<ExceptionInfo> ex) {
                # an error that no exception reports is shown at any verbosity level
                schema_terminal_printf("%s: DDL metadata callback failed while preserving an active schema error: "
                    "%s: %s\n", db.getDatasourceDesc(), ex.err, ex.desc);
            }
        }

        #! returns the name of the schema
        private abstract string getNameImpl();

        #! returns the version of the schema
        private abstract string getVersionImpl();

        #! returns index options
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom options
        */
        private *hash<auto> getIndexOptionsImpl() {
        }

        #! returns column options
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom options
        */
        private *hash<auto> getColumnOptionsImpl() {
        }

        #! returns schema creation options
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom options
        */
        private *hash<auto> getGenericOptionsImpl() {
        }

        #! returns table definitions
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getTablesImpl() {
        }

        #! returns sequence definitions
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getSequencesImpl() {
        }

        #! returns type definitions
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getTypesImpl() {
        }

        #! returns function definitions
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getFunctionsImpl() {
        }

        #! returns stored procedure definitions
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getProceduresImpl() {
        }

        #! returns (Oracle) package definitions
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getPackagesImpl() {
        }

        #! returns materialized view definitions
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getMaterializedViewsImpl() {
        }

        #! returns view definitions
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom
            configuration

            @since Schema 1.9.0
        */
        private *hash<auto> getViewsImpl() {
        }

        #! returns a hash of "strict reference data", describing the only data that can appear in the target table
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getStrictReferenceDataHashImpl() {
        }

        #! returns a hash of "normal reference data", describing data that must appear in the target table, however additional rows are also acceptable
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getReferenceDataHashImpl() {
        }

        #! returns a hash of "create-only reference data", describing data that is written to the table when the table is created
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getCreateOnlyReferenceDataImpl() {
        }

        #! returns a hash of "insert-only reference data", describing data that will only be inserted if missing, otherwise existing rows with changed data are left unchanged
        /** the default behavior of this method is to return @ref nothing, reimplement in subclasses to return custom configuration
        */
        private *hash<auto> getInsertOnlyReferenceDataImpl() {
        }

        #! returns @ref True "True" if the method can detect that DB objects defined in the schema exist in the database
        /** Currently this method checks if any of tables, sequences, functions, or procedures defined in the schema template exists.
            If so, this method returns @ref True "True", otherwise it returns @ref False "False"
        */
        private bool checkExistence() {
            # NOTE: we cannot check firstKey() only as before. It fails
            # if the tables hash is changed to contain non-existing table
            # at the 1st place.

            # object types are sorted by their cost of construction DESC
            if (db.supportsSequences() && schema.sequences) {
                foreach string name in (keys schema.sequences) {
                    if (db.getSequence(name)) {
                        return True;
                    }
                }
            }
            if (schema.functions) {
                foreach string name in (keys schema.functions) {
                    if (db.getFunction(name)) {
                        return True;
                    }
                }
            }
            if (schema.procedures) {
                foreach string name in (keys schema.procedures) {
                    if (db.getProcedure(name)) {
                        return True;
                    }
                }
            }
            if (schema.tables) {
                foreach string name in (keys schema.tables) {
                    if (hasInstalledTable(name)) {
                        return True;
                    }
                }
            }
            return False;
        }

        #! returns @ref True "True" if checkExistence() returns @ref False "False"
        private bool checkFirstTimeInstall() {
            return !checkExistence();
        }

        #! this method returns @ref True "True" if the schema can be dropped
        private bool checkDropSchema(bool force) {
            logpf("dropping schema version %s", version);
            return True;
        }

        #! this method returns @ref True "True" if the schema can be updated
        private bool checkUpdateSchema(bool force, reference<hash<auto>> initial_schema_info) {
            logpf("verifying/aligning schema version %s", version);
            return True;
        }

        #! this method is called after schema structural alignment has been executed but before schema reference data management
        private doPostAlignment(Tables table_cache, bool first_time_install, *hash<auto> initial_schema_info, int verbose) {
            doPostAlignment(table_cache, first_time_install, initial_schema_info);
        }

        #! this method is called after schema structural alignment has been executed but before schema reference data management
        private doPostAlignment(Tables table_cache, bool first_time_install, *hash<auto> initial_schema_info) {
            # this method intentionally left empty
        }

        #! this method is called to return the upsert strategy before schema reference data management
        private int getUpsertStrategy(bool first_time_install) {
            return first_time_install ? AbstractTable::UpsertInsertFirst : AbstractTable::UpsertUpdateFirst;
        }

        #! this method is called after schema reference data has been managed
        private postDataActions(Tables table_cache, bool first_time_install, *hash<auto> initial_schema_info, int verbose) {
            postDataActions(first_time_install);
        }

        #! this method is called after schema reference data has been managed
        private postDataActions(bool first_time_install) {
            # this method intentionally left empty
        }

        #! this method is called to perform schema reference data managment on the given table with the given data
        private doTable(AbstractTable table, list rows, int upsert_strategy, bool delete_others, int verbose,
                reference<hash<string, int>> sh) {
            # if we are reporting the status, then change to "UpsertSelectFirst" so that we can only report updated rows
            if (verbose > 0) {
                if (upsert_strategy != AbstractTable::UpsertInsertOnly)
                    upsert_strategy = AbstractTable::UpsertSelectFirst;
                log("checking table %s", table.getName());
            }

            bool dot = False;

            hash<string, int> tsh;
            code cb = sub (string table_name, hash row, int result) {
                if (result == AbstractTable::UR_Unchanged) {
                    if (verbose > 1) {
                        logProgress(".");
                        dot = True;
                    }
                    return;
                }
                string change = AbstractTable::UpsertResultMap{result};
                # increment table change
                ++tsh{change};
                # increment global change
                ++sh{change};
                if (!verbose)
                    logProgress(AbstractTable::UpsertResultLetterMap{result});
                else if (verbose > 1) {
                    if (dot) {
                        dot = False;
                        logProgress("\n");
                    }
                    log("* reference data %s: %y: %s", table_name, row, change);
                    log("checking table %s", table_name);
                }
            };

            table.upsertFromIterator(AbstractSchema::getRows(rows).iterator(), upsert_strategy, ("delete_others": delete_others, "info_callback": cb));

            # show table summary if verbose = 1
            if (verbose > 0) {
                if (tsh) {
                    if (verbose == 1 || dot)
                        logProgress("\n");
                    log("** reference data %s: %s", table.getName(), (foldl $1 + ", " + $2,
                        (map sprintf("%s: %d", $1.key, $1.value), tsh.pairIterator())));
                } else {
                    if (verbose > 1) {
                        if (dot)
                            logProgress("\n");
                        logProgress("** ");
                    }
                    log("OK (%d row%s verified)", (rows.size() - 1), (rows.size() - 1) == 1 ? "" : "s");
                }
            }
        }

        #! returns a list of hashes from a list of lists where the first list element in the top-level list is a list of column names, and subsequent lists are column values
        /** meant to be used to translate reference data lists into lists of hashes to be used for upserting in reference data tables during schema management
        */
        static list getRows(*softlist<auto> l) {
            list<auto> ql = ();
            *softlist<auto> hdr = shift l;

            foreach softlist<auto> data in (l) {
                ql += (map {$1: data[$#]}, hdr);
            }

            return ql;
        }

        #! combines option hashes into a single target option hash
        static hash combineOptions(*hash h, ...) {
            foreach *hash h1 in (argv) {
                # h1 can be NOTHING which will fail with RUNTIME-TYPE-ERROR: <lvalue> expects type '*hash', but got type 'int' instead
                if (!h1)
                    continue;
                map h{$1} = AbstractSchema::combineOptions(h{$1}, remove h1{$1}), keys h, h1.hasKey($1);
                h += h1;
            }
            # also the h can be NOTHING in case of no inputs
            return h ?? {};
        }
    }
} # namespace Schema
