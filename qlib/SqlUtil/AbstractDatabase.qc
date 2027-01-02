# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractDatabase class definition

/* AbstractDatabase.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the SqlUtil module
public namespace SqlUtil {
#! Lowercases a SQL routine signature or identifier outside single-quoted string literals and double-quoted identifiers
public string sub sqlutil_lwr_unquoted(string s) {
    string out = "";
    int len = s.length();
    int i = 0;
    while (i < len) {
        string ch = s[i];
        if (ch == "'" || ch == '"') {
            int start = i;
            ++i;
            while (i < len) {
                if (s[i] == ch) {
                    if (i + 1 < len && s[i + 1] == ch) {
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                ++i;
            }
            out += s.substr(start, i - start);
        } else {
            int start = i;
            while (i < len && s[i] != "'" && s[i] != '"') {
                ++i;
            }
            out += s.substr(start, i - start).lwr();
        }
    }
    return out;
}

#! temporary-table scope: the table exists only for the duration of the current transaction
/** with this scope, temporary-table storage is released when the transaction is committed or rolled back; maps to
    the driver-specific transaction-scoped temporary-table behavior (e.g. \c "on commit drop" for PostgreSQL,
    \c "on commit delete rows" for Oracle global temporary tables)

    @see @ref SqlUtil::AbstractDatabase::createTempTable()

    @since %SqlUtil 3.1
*/
public const TT_Transaction = "transaction";

#! temporary-table scope: the table persists for the duration of the database session
/** with this scope, temporary-table contents persist across transactions in the same session and must be dropped
    explicitly (for example, with @ref SqlUtil::TempTableHelper)

    @see @ref SqlUtil::AbstractDatabase::createTempTable()

    @since %SqlUtil 3.1
*/
public const TT_Session = "session";

#! the base abstract class for the database implementation
public class AbstractDatabase inherits AbstractSqlUtilBase {
    public {
        #! database options
        /** The following keys can be set for this option:
            - \c native_case: (\c bool_type) if @ref True "True" then objects will be returned in the case the database server returns them in even if the database server uses case-insensitive names; normally in this case %SqlUtil will convert the names to lower-case
        */
        const hash<auto> DatabaseOptions = (
            "native_case": Type::Boolean,
        );

        #! the keys of a column of a temporary table that give a native column definition (qore#9135)
        /** see @ref SqlUtil::AbstractDatabase::createTempTable() "createTempTable()"

            @since %SqlUtil 3.12.0
        */
        const list<string> TempTableNativeColumnKeys = ("native_type", "default_value_native", "driver");

        #! generic cache options
        /** The following keys can be set for this option:
            - \c table_cache: (@ref SqlUtil::Tables "Tables") an optional table cache for maintaining cached tables and foreign key relationships between tables
        */
        const hash<string, string> CacheOptions = (
            "table_cache": "Tables",
        );

        #! generic callback options
        /** The following keys can be set for this option:
            - \c info_callback: see @ref info_callback
            - \c sql_callback: see @ref sql_callback
            - \c sql_callback_executed: see @ref sql_callback_executed
            - \c error_callback: see @ref error_callback
        */
        const hash<auto> CallbackOptions = (
            "info_callback": "code",
            "sql_callback": "code",
            "sql_callback_executed": Type::Boolean,
            "error_callback": "code",
        );

        /** @defgroup info_actions Info Callback Action Codes
            These are the action codes used with the @ref info_callback in schema and table alignment
            @see
            - @ref ActionMap
            - @ref ActionDescMap
            - @ref ActionLetterMap
            */
        #/@{
        #! used when an existing object matches the template and no changes are made
        const AC_Unchanged = 0;

        #! used when a new object is created
        const AC_Create = 1;

        #! used when an object is dropped
        const AC_Drop = 2;

        #! used when an object is renamed
        const AC_Rename = 3;

        #! used when an object is modified in place
        const AC_Modify = 4;

        #! used when a table is truncated
        const AC_Truncate = 5;

        #! used when an element is added to an existing object
        const AC_Add = 6;

        #! used when an object is recreated (usually dropped and recreated in place)
        const AC_Recreate = 7;

        #! used when data is inserted in a table
        const AC_Insert = 8;

        #! used when data is updated in a table
        const AC_Update = 9;

        #! used when data is deleted in a table
        const AC_Delete = 10;

        #! used when dropping object but the object is not present
        const AC_NotFound = 11;
        #/@}

        #! maps from action codes to action descriptions
        const hash<string, string> ActionMap = (
            AC_Unchanged: "unchanged",
            AC_Create: "create",
            AC_Drop: "drop",
            AC_Rename: "rename",
            AC_Modify: "modify",
            AC_Truncate: "truncate",
            AC_Add: "add",
            AC_Recreate: "recreate",
            AC_Insert: "insert",
            AC_Update: "update",
            AC_Delete: "delete",
            AC_NotFound: "not found",
        );

        #! maps from action descriptions to action codes
        const hash<auto> ActionDescMap = (
            "unchanged": AC_Unchanged,
            "create": AC_Create,
            "drop": AC_Drop,
            "rename": AC_Rename,
            "modify": AC_Modify,
            "truncate": AC_Truncate,
            "add": AC_Add,
            "recreate": AC_Recreate,
            "insert": AC_Insert,
            "update": AC_Update,
            "delete": AC_Delete,
            "not found": AC_NotFound,
        );

        #! maps from action codes to action letter codes
        const hash<string, string> ActionLetterMap = (
            AC_Unchanged: ".",
            AC_Create: "C",
            AC_Drop: "D",
            AC_Rename: "N",
            AC_Modify: "M",
            AC_Truncate: "T",
            AC_Add: "A",
            AC_Recreate: "R",
            AC_Insert: "I",
            AC_Update: "U",
            AC_Delete: "X",
            AC_NotFound: ".",
        );

        #! default generic creation options
        /** This option is comprised of @ref AbstractDatabase::CallbackOptions plus the following keys:
            - \c replace: (\c bool_type) if @ref True "True" and supported by the underlying db driver, \c "create or replace" text is used when creating objects
            - \c table_cache: (@ref SqlUtil::Tables "Tables") an optional table cache for maintaining cached tables and foreign key relationships between tables
            - \c data_tablespace: (@ref string_type) a string giving the data tablespace to use for tables
            - \c index_tablespace: (@ref string_type) a string giving the index tablespace to use for indexes
        */
        const CreationOptions = CallbackOptions + (
            "replace": Type::Boolean,
            "table_cache": "Tables",
            "data_tablespace": Type::String,
            "index_tablespace": Type::String,
        );

        #! default generic schema description / alignment options
        /** Currently this option is identical to @ref AbstractDatabase::CreationOptions plus the following keys:
            - @c timestamp_source_zones: target table and column zone map, see @ref sqlutil_timestamp_alignment
            - \c force: (\c bool_type) is @ref True "True" and supported by the underlying db driver, \c FORCE or \c CASCADE options are used when dropping or aligning objects
        */
        const AlignSchemaOptions = CreationOptions + (
            "timestamp_source_zones": Type::Hash,
            "force": Type::Boolean,
        );

        #! default generic drop schema options
        /** Currently this option is identical to @ref AbstractDatabase::CallbackOptions plus the following keys:
            - \c force: (\c bool_type) is @ref True "True" and supported by the underlying db driver, \c FORCE or \c CASCADE options are used when dropping objects
        */
        const DropSchemaOptions = CallbackOptions + (
            "force": Type::Boolean,
        );

        #! default generic schema description keys
        /** The following keys can be set in @ref schema_desc_hash "schema description hashes":
            - \c tables: a hash keyed by table name set to @ref table_desc_hash "table description hash" values
            - \c table_map: a hash for automatically renaming tables; if the source name (key) exists and the target name (value) does not exist, then the source table is automatically renamed
            - \c sequences: a hash keyed by sequence name set to @ref AbstractDatabase::SequenceDescriptionOptions "sequence hash<auto> description" values
            - \c sequence_map: a hash for automatically renaming sequences; if the source name (key) exists and the target name (value) does not exist, then the source sequence is automatically renamed
            - \c functions: a hash keyed by function name set to function source string values
            - \c function_map: a hash for automatically renaming functions; if the source name (key) exists and the target name (value) does not exist, then the source function is automatically renamed
            - \c procedures: a hash keyed by procedure name set to procedure source string values
            - \c procedure_map: a hash for automatically renaming procedures; if the source name (key) exists and the target name (value) does not exist, then the source procedure is automatically renamed

            @see @ref schema_desc_hash for more information
        */
        const hash<auto> SchemaDescriptionOptions = (
            "tables": Type::Hash,
            "table_map": Type::Hash,

            "sequences": Type::Hash,
            "sequence_map": Type::Hash,

            "functions": Type::Hash,
            "function_map": Type::Hash,

            "procedures": Type::Hash,
            "procedure_map": Type::Hash,

            # views (issue #1427); see ViewDescriptionOptions
            "views": Type::Hash,
            "view_map": Type::Hash,
        );

        #! generic view description keys
        /** A view in the \c "views" key of a @ref schema_desc_hash "schema description hash" is described by the
            source of its query (a string) or by a hash with the following keys:
            - \c src: (@ref string_type) the source of the query of the view; required unless \c drop is
              @ref True "True"
            - \c comment: (@ref string_type) the comment of the view, on databases whose driver supports view comments
              (see @ref SqlUtil::AbstractDatabase::supportsViewComments() "supportsViewComments()"); it is ignored on
              others
            - \c drop: (\c bool_type) if @ref True "True", the view is dropped if it exists

            Other keys of a view description hash, such as the attributes of a view in the description that
            SchemaReverse gave for a view before SqlUtil 3.11.0, are ignored.

            @see @ref schema_views

            @since SqlUtil 3.11.0
        */
        const hash<auto> ViewDescriptionOptions = {
            "src": Type::String,
            "comment": Type::String,
            "drop": Type::Boolean,
        };

        #! default generic sequence description keys
        /** The following keys can be set in sequence description hashes:
            - \c start: (@ref int_type) the starting value for the sequence
            - \c increment: (@ref int_type) the increment value for the sequence
            - \c end: (@ref int_type) the ending value for the sequence
        */
        const hash<auto> SequenceDescriptionOptions = (
            "start": Type::Int,
            "increment": Type::Int,
            "end": Type::Int,
            # the maximum value (an alias for "end"); since SqlUtil 3.11.0
            "max": Type::Int,
            # the minimum value; since SqlUtil 3.11.0
            "min": Type::Int,
            # True if the sequence restarts at its minimum (or maximum) value when it reaches its maximum (or
            # minimum); since SqlUtil 3.11.0
            "cycle": Type::Boolean,
            # the number of sequence values cached: a positive number caches that many values, 0 means no cache,
            # and the key absent means the database default; not every database has a sequence cache (PostgreSQL
            # has none in this model and ignores the option); since SqlUtil 3.11.0
            "cache": Type::Int,
        );

        #! Options for computeStatistics()
        const hash<string, string> ComputeStatisticsOptions = (
            "tables"            : "softstringlist",
        );

        #! Options for reclaimSpace()
        const hash<string, string> ReclaimSpaceOptions = (
            "tables"            : "softstringlist",
        );
    }

    private {
        #! native case option
        bool native_case = False;

        # AbstractDatabase::getPhysicalSize() return in a case of no data
        const GET_PHYSICAL_DB_SIZE_NOVAL = -1;
    }

    #! creates the object; private constructor
    /** @param nds the AbstractDatasource for the connection to the database
        @param nopts a hash of options for the function creation string; see @ref AbstractDatabase::DatabaseOptions for common options; each driver can support additional driver-specific options

        @throw OPTION-ERROR invalid or unsupported option passed
        */
    private constructor(AbstractDatasource nds, *hash nopts) : AbstractSqlUtilBase(nds, nopts) {
        validateOptionsIntern("OPTION-ERROR", getDatabaseOptions(), \nopts);
        if (nopts.native_case)
            native_case = True;
    }

    #! See @ref DBFeaturesConstants
    list features() {
        return featuresImpl();
    }

    #! begins a transaction on the underlying @ref Qore::SQL::AbstractDatasource
    beginTransaction() {
        ds.beginTransaction();
    }

    #! commits the current transaction on the underlying @ref Qore::SQL::AbstractDatasource
    commit() {
        ds.commit();
    }

    #! rolls back the current transaction on the underlying @ref Qore::SQL::AbstractDatasource
    rollback() {
        ds.rollback();
    }

    static doOkCallback(*hash<auto> opt, int ac, string type, string name, *string table, *string info) {
        if (opt.info_callback) {
            bool c = (type == "column");
            if (c)
                name = sprintf("%s.%s", table, name);

            string str = sprintf("%s %s", type, name);
            if (table && !c)
                str += sprintf(" on %s", table);

            if (ac == AC_Unchanged)
                str += " does not need updating";
            else if (ac == AC_NotFound)
                str += " does not exist or has already been dropped";

            if (info)
                str += sprintf(" (%s)", info);

            # the code of the caller reads the catalog itself (qore#9714)
            *AbstractAlignCatalog catalog = sqlutil_set_align_catalog(NOTHING);
            on_exit sqlutil_set_align_catalog(catalog);
            opt.info_callback(str, ac, type, name, table, NOTHING, info);
        }
    }

    static private runInfoCallback(code info_callback, int ac, string type, string name, *string table,
            *string new_name, *string info) {
        bool c = (type == "column");
        if (c)
            name = sprintf("%s.%s", table, name);
        string str = sprintf("%s %s %s", ActionMap{ac}, type, name);
        if (table && !c)
            str += sprintf(" %s %s", ac == AC_Drop ? "from" : "on", table);
        if (new_name)
            str += sprintf(" to %s", new_name);
        if (info)
            str += sprintf(" (%s)", info);
        # the code of the caller reads the catalog itself (qore#9714)
        *AbstractAlignCatalog catalog = sqlutil_set_align_catalog(NOTHING);
        on_exit sqlutil_set_align_catalog(catalog);
        info_callback(str, ac, type, name, table, new_name, info);
    }

    static *string doCallback(*hash<auto> opt, *string sql, int ac, string type, string name, *string table,
            *string new_name, *string info) {
        if (!sql)
            return;
        if (opt.info_callback) {
            AbstractDatabase::runInfoCallback(opt.info_callback, ac, type, name, table, new_name, info);
        }
        if (opt.sql_callback) {
            # the code of the caller reads the catalog itself and can change the database (qore#9714)
            *AbstractAlignCatalog catalog = sqlutil_set_align_catalog(NOTHING);
            on_exit sqlutil_resume_align_catalog_after_sql(catalog);
            try {
                opt.sql_callback(sql);
            } catch (hash<ExceptionInfo> ex) {
                if (opt.error_callback) {
                    opt.error_callback(ac, type, name, table, new_name, info, sql, ex);
                }
                rethrow;
            }
        }
        return sql;
    }

    static list doCallback(*hash<auto> opt, list sql, int ac, string type, string name, *string table,
            *string new_name, *string info) {
        if (!sql)
            return sql;
        if (opt.info_callback) {
            AbstractDatabase::runInfoCallback(opt.info_callback, ac, type, name, table, new_name, info);
        }
        if (opt.sql_callback) {
            # the code of the caller reads the catalog itself and can change the database (qore#9714)
            *AbstractAlignCatalog catalog = sqlutil_set_align_catalog(NOTHING);
            on_exit sqlutil_resume_align_catalog_after_sql(catalog);
            string my_sql;
            try {
                map opt.sql_callback(my_sql = $1), sql;
            } catch (hash<ExceptionInfo> ex) {
                if (opt.error_callback) {
                    opt.error_callback(ac, type, name, table, new_name, info, my_sql, ex);
                }
                rethrow;
            }
        }
        return sql;
    }

    #! executes some SQL with optional arguments so that if an error occurs the current transaction state is not lost
    /** @par Example:
        @code{.py}
t.tryExec("drop table tmp_table");
        @endcode

        Include any arguments in the parameter list after the \a sql argument

        @param sql the SQL to execute

        @return any return value from the SQL command executed

        @throw PERMISSION-DENIED the calling code is restricted from database access, does not own this object (see
        @ref SqlUtil::AbstractSqlUtilBase::getDatasourceOwner() "getDatasourceOwner()") and is not library code: the
        method gives no more than getDatasource() (since %SqlUtil 3.12.0)
        */
    auto tryExec(string sql) {
        # the method runs SQL that the caller gives on the connection, or gives a statement of the connection, which
        # runs any SQL: code restricted from database access calls it only on an object that it created, as it gets the
        # connection (getDatasource()) only from such an object; the check is in this method itself, as it reads the
        # frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "an SQL statement to execute");
        }
        return tryExecArgsImpl(sql, argv);
    }

    #! executes some SQL with optional arguments so that if an error occurs the current transaction state is not lost
    /** @par Example:
        @code{.py}
t.tryExec("delete from tmp_table where id = %v and name = %v", arglist);
        @endcode

        @param sql the SQL to execute
        @param args the bind / placeholder or other arguments corresponding to the SQL string

        @return any return value from the SQL command executed

        @throw PERMISSION-DENIED the calling code is restricted from database access, does not own this object (see
        @ref SqlUtil::AbstractSqlUtilBase::getDatasourceOwner() "getDatasourceOwner()") and is not library code: the
        method gives no more than getDatasource() (since %SqlUtil 3.12.0)
        */
    auto tryExecArgs(string sql, *softlist<auto> args) {
        # the method runs SQL that the caller gives on the connection, or gives a statement of the connection, which
        # runs any SQL: code restricted from database access calls it only on an object that it created, as it gets the
        # connection (getDatasource()) only from such an object; the check is in this method itself, as it reads the
        # frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "an SQL statement to execute");
        }
        return tryExecArgsImpl(sql, args);
    }

    #! executes some SQL so that if an error occurs the current transaction state is not lost
    /** @par Example:
        @code{.py}
t.tryExecRaw("drop table tmp_table");
        @endcode

        Include any arguments in the parameter list after the \a sql argument

        @param sql the SQL to execute

        @return any return value from the SQL command executed

        @throw PERMISSION-DENIED the calling code is restricted from database access, does not own this object (see
        @ref SqlUtil::AbstractSqlUtilBase::getDatasourceOwner() "getDatasourceOwner()") and is not library code: the
        method gives no more than getDatasource() (since %SqlUtil 3.12.0)
        */
    auto tryExecRaw(string sql) {
        # the method runs SQL that the caller gives on the connection, or gives a statement of the connection, which
        # runs any SQL: code restricted from database access calls it only on an object that it created, as it gets the
        # connection (getDatasource()) only from such an object; the check is in this method itself, as it reads the
        # frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "an SQL statement to execute");
        }
        return tryExecRawImpl(sql);
    }

    #! accepts a hash argument describing a database schema and returns a list of SQL strings that can be used to align the structure and configuration of the current schema with that of the argument; if the objects described are identical then an empty list is returned
    /** @par Example:
        @code{.py}
list l = db.getAlignSql(schema_hash);
        @endcode

        @param schema_hash the @ref schema_desc_hash "schema description hash" that decribes the target state of the schema
        @param opt a hash of options for the SQL creation strings; see @ref AbstractDatabase::AlignSchemaOptions for common options; each driver can support additional driver-specific options
        @param table_cache an optional object of class Tables to return the cache of AbstractTable objects keyed by table name for the schema template (ie target table definitions)

        @return a list of SQL strings that can be used to align the structure and configuration of the current schema with that of the argument; if the objects described are identical then an empty list is returned

        The foreign constraints between the tables of the schema are aligned whatever the order of the tables (see
        @ref SqlUtil::SchemaForeignConstraintAlignment "SchemaForeignConstraintAlignment"): the foreign constraints
        that reference a key or index that the alignment drops or recreates are dropped before it, and a foreign
        constraint is added after the table that it references is aligned.

        @throw SCHEMA-DESCRIPTION-ERROR the @ref schema_desc_hash "schema description hash" has an error or a required object does not exist
        @throw OPTION-ERROR invalid or unsupported option passed
        @throw FOREIGN-CONSTRAINT-ERROR a foreign constraint of a table description references columns of another
        table of the schema that are a unique key of the table in the database, but not in its description, so that
        it would not reference a unique key; raised before any SQL
        @throw TIMESTAMP-ZONE-ALIGNMENT-ERROR populated timestamp conversion without a valid explicit zone
        @throw TIMESTAMP-ZONE-ALIGNMENT-NOT-SUPPORTED a zone conversion requires a manual migration
        @throw TIMESTAMP-ZONE-ALIGNMENT-RECOVERY an unfinished Oracle redefinition requires inspection
        @throw TRIGGER-ERROR as for @ref SqlUtil::AbstractTable::getAlignSql() "AbstractTable::getAlignSql()", for a
        table of the schema
        @throw TRIGGER-WHEN-NORMALIZATION-ERROR as for @ref SqlUtil::AbstractTable::getAlignSql()
        "AbstractTable::getAlignSql()", for a table of the schema, including the note on an aborted transaction of the
        caller
    */
    list<auto> getAlignSql(hash schema_hash, *hash<auto> opt, *Tables table_cache) {
        # the method takes SQL text from the caller (a schema description or a function object: the source of views,
        # functions, procedures, types, packages, triggers and check constraints, native column types, index expressions
        # and partition bounds, which the alignment writes, and that some drivers run on the connection to compare
        # them), which runs on the connection: code restricted from database access calls it only on an object that it
        # created, as for tryExecRaw(); the check is in this method itself, as it reads the frame of the method that
        # calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # the SQL source of a schema description of code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            *string what = sqlutil_description_sql_text(schema_hash, True);
            if (what) {
                sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(), what);
            }
        }
        validateOptionsIntern("SCHEMA-DESCRIPTION-ERROR", getSchemaDescriptionOptions(), \schema_hash);
        validateOptionsIntern("OPTION-ERROR", getAlignSchemaOptions(), \opt);
        validateHashKeysForWhitespaces(schema_hash);

        # the driver can read the catalog for all the objects of the description at once (qore#9714); the reader is only
        # for this call, and an alignment that a callback of another one makes has a reader of its own
        *AbstractAlignCatalog old_catalog = sqlutil_set_align_catalog(getAlignCatalogImpl(schema_hash));
        on_exit sqlutil_set_align_catalog(old_catalog);

        # get creation options
        *hash copt = opt{getAlignSchemaOptions().keys()};

        if (!table_cache)
            table_cache = new Tables();
        # the table objects that the alignment creates on this object's connection belong to this object's owner from
        # their creation, before they are put in the caller's table cache or its callbacks run (qore#8977); this is a
        # backstop for an object that a driver creates otherwise, also when the alignment raises an error
        *hash<auto> cached_before = table_cache.getHash();
        on_exit passDatasourceOwnerToNewTables(table_cache, cached_before);
        # the options of the tables that the alignment creates on this object's connection
        hash<auto> table_opts = {"datasource_of": self};

        # setup db table cache
        opt.db_table_cache = new Tables();

        list l = ();

        list<string> drv = getDriverOptionKeys();
        AbstractDatabase::checkDriverOptions(\schema_hash, drv);
        AbstractDatabase::checkDriverOptions(\schema_hash.sequence_map, drv);
        AbstractDatabase::checkDriverOptions(\schema_hash.sequences, drv);

        # the tables that table_map renames: a source that exists to a target that does not; an existing target is
        # aligned as described and the source is left as it is (issue #6729)
        AbstractDatabase::checkDriverOptions(\schema_hash.table_map, drv);
        hash<string, Table> table_renames = {};
        # each source and target name; iterating the hash itself gave the hash, so any table_map raised an error
        foreach hash<auto> th in (schema_hash.table_map.pairIterator()) {
            if (th.value.typeCode() != NT_STRING)
                throw "SCHEMA-DESCRIPTION-ERROR", sprintf("table_map %s value is not a string in the schema "
                    "description hash; got type %y instead (%s)",
                    DataProvider::AbstractDataProvider::getErrorName(th.key), th.value.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(th.value));

            # the tables of the alignment are created with the datasource that the calling code gave with this
            # object (qore#8947)
            Table t(ds, th.key, table_opts + {"caller_datasource": True});
            if (t.checkExistence() && !(new Table(ds, th.value, table_opts)).checkExistence()) {
                table_renames{th.value} = t;
            }
        }

        # create template tables; every section of a schema description is optional; no SQL is run before the
        # foreign constraints of the templates are checked below
        AbstractDatabase::checkDriverOptions(\schema_hash.tables, drv);
        hash<string, code<list<auto>()>> prepared_tables;
        if (schema_hash.tables) {
            table_cache.populate(ds, schema_hash.tables, copt + table_opts);
            *hash<string, bool> renamed = map {$1: True}, keys table_renames;
            opt.foreign_constraint_alignment = getForeignConstraintAlignmentUnlocked(schema_hash, table_cache,
                opt.db_table_cache, renamed);
            # a template whose foreign constraint would not reference a unique key is refused before any SQL
            opt.foreign_constraint_alignment.checkTemplates();
            foreach string dest in (keys schema_hash.tables) {
                AbstractTable target = table_cache{dest};
                *AbstractTable current = exists table_renames{dest} ? table_renames{dest}.getTable()
                    : (opt.db_table_cache.hasKey(dest) ? opt.db_table_cache{dest} : NOTHING);
                if (current) {
                    *code<list<auto>()> prepared = current.prepareSchemaTableAlignment(target,
                        opt + schema_hash.tables{dest}.rename + {"table_cache": table_cache});
                    if (prepared) {
                        prepared_tables{dest} = prepared;
                    }
                }
            }
        }

        # call driver-specific align schema sql function (start)
        list tl = getAlignSqlImpl(schema_hash, opt + ("start": True));
        if (tl) l += tl;

        # rename any sequences
        HashIterator i(schema_hash.sequence_map);
        while (i.next()) {
            string key = i.getKey();
            auto value = i.getValue();
            if (value.typeCode() != NT_STRING)
                throw "SCHEMA-DESCRIPTION-ERROR", sprintf("sequence_map %s value is not a string in the schema "
                    "description hash; got type %y instead (%s)", DataProvider::AbstractDataProvider::getErrorName(key),
                    value.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(value));

            *AbstractSequence seq = getSequence(key);
            # a sequence is renamed only when the target does not exist; an existing target is aligned as described
            # (issue #6729)
            if (seq && !getSequence(value)) {
                l += AbstractDatabase::doCallback(opt, seq.getRenameSql(value), AC_Rename, "sequence", key, NOTHING, value);
                # remove sequence from list since we know it exists
                remove schema_hash.sequences{value};
            }
        }

        # create any missing sequences
        i = new HashIterator(schema_hash.sequences);
        while (i.next()) {
            string name = i.getKey();

            if (i.getValue().typeCode() != NT_HASH) {
                throw "SEQUENCE-DESCRIPTION-ERROR",
                        sprintf("sequence %s schema definition has to be hash, but it's %s",
                                DataProvider::AbstractDataProvider::isEncodingInvalid(name)
                                    ? DataProvider::AbstractDataProvider::getErrorName(name)
                                    : "'" + name + "'",
                                i.getValue().type());
            }

            hash<auto> sh = i.getValue();
            validateOptionsIntern("SEQUENCE-DESCRIPTION-ERROR", getSequenceDescriptionOptions(), \sh);

            # see if sequence exists; if it does, align its parameters by altering it, so that its current value
            # is preserved (a driver that cannot alter a parameter raises a described exception; see getAlterSql())
            *AbstractSequence existing = getSequence(name);
            if (existing) {
                *softlist<string> alter = existing.getAlterSql(sh, opt);
                map l += AbstractDatabase::doCallback(opt, $1, AC_Modify, "sequence", name), alter;
                continue;
            }

            # the alignment options are not sequence creation options, so they are not passed on
            AbstractSequence seq = makeSequenceFromDescription(name, sh);
            l += AbstractDatabase::doCallback(opt, seq.getCreateSql(), AC_Create, "sequence", name);
        }

        # rename any tables
        foreach hash<auto> th in (table_renames.pairIterator()) {
            Table t = th.value;
            # a table that the schema describes is renamed by its alignment below, which reads it under its name
            # before the rename: the rename is not made twice (issue #6721)
            if (!schema_hash.tables{th.key}) {
                l += AbstractDatabase::doCallback(opt, t.getRenameSql(th.key), AC_Rename, "table", t.getName(),
                    NOTHING, th.key);
            }
            opt.db_table_cache.add(th.key, t);
        }

        # now process DB tables
        foreach string name in (schema_hash.tables.keyIterator()) {
            #printf("processing table %y\n", name);
            AbstractTable t;
            if (opt.db_table_cache.hasKey(name))
                t = opt.db_table_cache{name};
            else {
                t = (new Table(ds, name, table_opts)).getTable();
                # store in db_table_cache
                opt.db_table_cache.add(name, t);
            }

            tl = prepared_tables{name} ? prepared_tables{name}()
                : t.getAlignSql(table_cache{name}, opt + schema_hash.tables{name}.rename + {"table_cache": table_cache});
            if (tl)
                l += tl;
            opt.foreign_constraint_alignment.tableAligned(name);
        }

        # add the foreign constraints that reference tables that were not aligned yet when their tables were aligned
        if (opt.foreign_constraint_alignment) {
            l += opt.foreign_constraint_alignment.getDeferredSql(opt);
        }

        tl = alignCodeUnlocked("function", schema_hash, \getFunction(), \makeFunction(), opt, Type::String);
        if (tl) l += tl;

        tl = alignCodeUnlocked("procedure", schema_hash, \getProcedure(), \makeProcedure(), opt, Type::String);
        if (tl) l += tl;

        # issue #1427: views, after the tables and the code that they can use
        tl = alignViewsUnlocked(schema_hash, opt);
        if (tl) l += tl;

        # call driver-specific align schema sql function (end)
        tl = getAlignSqlImpl(schema_hash, opt);
        if (tl) l += tl;

        return l;
    }

    #! Returns the object that reads the catalog for all the objects of a schema description at once, or @ref nothing
    /** The base class method returns @ref nothing "nothing": the driver reads the catalog for each object.

        @param schema_hash the schema description; its options were validated, but not the values in it, so that an
        implementation must accept values of any type and leave their errors to the alignment; it runs no SQL

        @return the catalog reader for one call of getAlignSql(), or @ref nothing

        @since SqlUtil 3.23.0
    */
    private *AbstractAlignCatalog getAlignCatalogImpl(hash<auto> schema_hash) {
        return;
    }

    #! returns the foreign constraints of the tables of a schema alignment
    /** The tables of the schema that exist in the database are read with their foreign constraints and stored in the
        table cache for the database, before any table is aligned, so that the foreign constraints that reference a
        table are known whatever the order of the tables; a table that the schema renames (\c table_map) is not
        read under its new name, which it does not have before the rename

        @param schema_hash the schema description
        @param table_cache the template tables of the schema
        @param db_table_cache the cache of the tables in the database
        @param renamed the new names of the tables that \c table_map renames: a target that exists is not renamed
        onto, and is read as any other table of the schema (issue #6729)

        @return the foreign constraints of the tables of the schema alignment

        @since SqlUtil 3.11.0
    */
    private SchemaForeignConstraintAlignment getForeignConstraintAlignmentUnlocked(hash<auto> schema_hash,
            Tables table_cache, Tables db_table_cache, *hash<string, bool> renamed) {
        hash<string, AbstractTable> live = {};
        foreach string name in (schema_hash.tables.keyIterator()) {
            if (renamed{name}) {
                continue;
            }
            *AbstractTable t = db_table_cache.getIfExists(ds, name);
            if (t) {
                live{name} = t;
            }
        }
        return new SchemaForeignConstraintAlignment(table_cache, live);
    }

    #! accepts a hash argument describing a database schema and returns a list of SQL strings that can be used to drop any existing objects described in the schema; if none of the described objects exist, then an empty list is returned
    /** @par Example:
        @code{.py}
list l = db.getDropSchemaSql(schema_hash);
        @endcode

        @param schema_hash the @ref schema_desc_hash "schema description hash" that decribes the state of the schema
        @param opt a hash of options for the SQL creation strings; see @ref AbstractDatabase::DropSchemaOptions for common options; each driver can support additional driver-specific options

        @return a list of SQL strings that can be used to drop any existing objects in the database; if none of the described objects exist, then an empty list is returned

        @throw SCHEMA-DESCRIPTION-ERROR the @ref schema_desc_hash "schema description hash" has an error
        @throw OPTION-ERROR invalid or unsupported option passed
    */
    list<auto> getDropSchemaSql(hash schema_hash, *hash<auto> opt) {
        validateOptionsIntern("SCHEMA-DESCRIPTION-ERROR", getSchemaDescriptionOptions(), \schema_hash);
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);

        list l = ();

        list<string> drv = getDriverOptionKeys();
        AbstractDatabase::checkDriverOptions(\schema_hash, drv);

        # call driver-specific align schema sql function (start)
        list tl = getDropSchemaSqlImpl(schema_hash, opt + ("start": True));
        if (tl) l += tl;

        # issue #1427: drop views first, as they can use the tables and the code
        AbstractDatabase::checkDriverOptions(\schema_hash.views, drv);
        foreach string name in (schema_hash.views.keyIterator()) {
            *AbstractView v = getView(name);
            if (v) {
                l += AbstractDatabase::doCallback(opt, v.getDropSql(opt), AC_Drop, "view", name);
            }
        }

        # now process DB procedures
        AbstractDatabase::checkDriverOptions(\schema_hash.procedures, drv);

        # drop procedures
        tl = dropSqlUnlocked("procedure", schema_hash, \getProcedure(), \makeProcedureIntern(), opt, Type::String);
        if (tl) l += tl;

        # now process DB functions
        AbstractDatabase::checkDriverOptions(\schema_hash.functions, drv);

        # drop functions
        tl = dropSqlUnlocked("function", schema_hash, \getFunction(), \makeFunctionIntern(), opt, Type::String);
        if (tl) l += tl;

        # now process DB tables
        AbstractDatabase::checkDriverOptions(\schema_hash.tables, drv);

        # setup tables with names from description but contents from DB
        Tables tables();
        map tables.getIfExists(ds, $1), schema_hash.tables.keyIterator();
        foreach AbstractTable t in (tables.dropIterator()) {
            l += AbstractDatabase::doCallback(opt, t.getDropSql(), AC_Drop, "table", t.getName());
        }

        # now process DB sequences
        AbstractDatabase::checkDriverOptions(\schema_hash.sequences, drv);

        # drop sequences
        tl = dropSqlUnlocked("sequence", schema_hash, \getSequence(), \makeSequenceFromDescription(), opt, Type::Hash);
        if (tl) l += tl;

        # call driver-specific align schema sql function (end)
        # Option "force" is here to drop all objects (where required)
        # without dependencies checking (Oracle NTY for now)
        tl = getDropSchemaSqlImpl(schema_hash, opt + ("force": True) );
        if (tl) l += tl;

        return l;
    }

    private list dropSqlUnlocked(string type, hash schema_hash, code get, code make, *hash<auto> opt,
            string make_arg_type) {
        list l = ();
        hash copt = getCreationOptions();
        list<string> drv = getDriverOptionKeys();

        # drop objects
        reference<hash> fmap = \schema_hash{type + "s"};
        AbstractDatabase::checkDriverOptions(\fmap, drv);
        foreach string name in (fmap.keyIterator()) {
            AbstractSqlUtilBase::validateOptionIntern("SCHEMA-DESCRIPTION-ERROR", make_arg_type, \fmap{name}, name,
                type + "s");

            # make template object
            object tmpl = make(name, fmap{name}, opt.(copt.keys()));

            # see if object exists
            *object f = get(name);
            if (f)
                l += AbstractDatabase::doCallback(opt, tmpl.getDropSql(opt), AC_Drop, type, name);
            else
                AbstractDatabase::doOkCallback(opt, AC_NotFound, type, name);
        }

        return l;
    }

    #! Returns the SQL that aligns the views of a schema description
    /** Views in \c view_map are renamed; a view that does not exist is created; a view whose query differs, as the
        database normalizes it (see viewSourceEqualImpl()), is dropped and created again; a view described with
        \c drop is dropped if it exists; the comment of a view is set, changed or removed on databases whose driver
        supports view comments

        @since SqlUtil 3.11.0
    */
    private list<auto> alignViewsUnlocked(hash<auto> schema_hash, *hash<auto> opt) {
        list<auto> l = ();
        list<string> drv = getDriverOptionKeys();
        hash<string, AbstractView> view_cache;

        # rename views
        AbstractDatabase::checkDriverOptions(\schema_hash.view_map, drv);
        foreach hash<auto> i in (schema_hash.view_map.pairIterator()) {
            if (i.value.typeCode() != NT_STRING) {
                throw "SCHEMA-DESCRIPTION-ERROR", sprintf("view_map %s value is not a string in the schema "
                    "description hash; got type %y instead (%s)",
                    DataProvider::AbstractDataProvider::getErrorName(i.key), i.value.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(i.value));
            }
            *AbstractView v = getView(i.key);
            if (v && !getView(i.value)) {
                l += AbstractDatabase::doCallback(opt, v.getRenameSql(i.value, opt), AC_Rename, "view", i.key,
                    NOTHING, i.value);
                v.name = i.value;
                view_cache{i.value} = v;
            }
        }

        AbstractDatabase::checkDriverOptions(\schema_hash.views, drv);
        foreach hash<auto> i in (schema_hash.views.pairIterator()) {
            string name = i.key;
            hash<auto> vh;
            switch (i.value.typeCode()) {
                case NT_STRING: vh.src = i.value; break;
                # the other keys, such as the attributes of a view in the description that SchemaReverse gave for a
                # view before SqlUtil 3.11.0 (ex: "updatable"), are ignored
                case NT_HASH: vh = i.value{keys ViewDescriptionOptions}; break;
                default:
                    throw "VIEW-DESCRIPTION-ERROR", sprintf("view %s: expecting a string query or a view description "
                        "hash; got type %y instead", DataProvider::AbstractDataProvider::getErrorName(name),
                        i.value.type());
            }
            # the tag of the errors of the view description: a name that is not valid in its encoding is described
            # (qore#9006); the check for whitespace no longer raises INVALID-ENCODING for it first
            validateOptionsIntern("VIEW-DESCRIPTION-ERROR", ViewDescriptionOptions, \vh,
                DataProvider::AbstractDataProvider::isEncodingInvalid(name)
                    ? DataProvider::AbstractDataProvider::getErrorName(name)
                    : name);

            *AbstractView v = view_cache{name} ?? getView(name);

            if (vh.drop) {
                if (v) {
                    l += AbstractDatabase::doCallback(opt, v.getDropSql(opt), AC_Drop, "view", name);
                }
                continue;
            }
            if (!vh.src.val()) {
                throw "VIEW-DESCRIPTION-ERROR", sprintf("view %s: the description has no \"src\" key with the query "
                    "of the view", DataProvider::AbstractDataProvider::getErrorName(name));
            }

            *string comment = supportsViewComments() && vh.comment.val() ? vh.comment : NOTHING;
            AbstractView tmpl = makeViewImpl(name, trim(vh.src));
            if (!v) {
                l += AbstractDatabase::doCallback(opt, tmpl.getCreateSql(opt), AC_Create, "view", name);
                if (comment) {
                    l += AbstractDatabase::doCallback(opt, getViewCommentSqlImpl(tmpl, comment, NOTHING),
                        AC_Add, "view comment", name);
                }
                continue;
            }

            bool recreated;
            if (!viewSourceEqualImpl(v, tmpl)) {
                l += AbstractDatabase::doCallback(opt, v.getDropSql(opt), AC_Drop, "view", name);
                l += AbstractDatabase::doCallback(opt, tmpl.getCreateSql(opt), AC_Create, "view", name);
                recreated = True;
            } else {
                AbstractDatabase::doOkCallback(opt, AC_Unchanged, "view", name);
            }

            if (supportsViewComments()) {
                # a view created again has no comment
                *string live_comment = recreated ? NOTHING : (v.comment.val() ? v.comment : NOTHING);
                if ((comment ?? "") != (live_comment ?? "")) {
                    l += AbstractDatabase::doCallback(opt, getViewCommentSqlImpl(tmpl, comment, live_comment),
                        AC_Modify, "view comment", name);
                }
            }
        }

        return l;
    }

    #! Returns @ref True if the driver supports view comments
    /** The comment of a view of a @ref schema_desc_hash "schema description" is created and aligned, and given in
        @ref SqlUtil::AbstractView::comment "AbstractView::comment", only on a database whose driver supports view
        comments; the default implementation returns @ref False

        @since SqlUtil 3.11.0
    */
    bool supportsViewComments() {
        return False;
    }

    #! Returns a view object for a view of a schema description, made from its query
    /** @param name the name of the view
        @param src the source of the query of the view

        @return the view object; the default implementation raises an exception

        @throw VIEW-ERROR the driver does not support views in schema descriptions

        @since SqlUtil 3.11.0
    */
    private AbstractView makeViewImpl(string name, string src) {
        throw "VIEW-ERROR", sprintf("the %y driver does not support views in schema descriptions",
            ds.getDriverName());
    }

    #! Returns @ref True if the query of a view in the database is the query of a view of a schema description
    /** The default implementation compares the queries with their whitespace collapsed, without a trailing
        semicolon, for databases that keep the query of a view as it is given; a driver whose database keeps it in
        another form overrides it to compare them as the database normalizes them

        @param live the view in the database
        @param tmpl the view of the schema description

        @since SqlUtil 3.11.0
    */
    private bool viewSourceEqualImpl(AbstractView live, AbstractView tmpl) {
        return AbstractDatabase::normalizeViewSource(live.src) == AbstractDatabase::normalizeViewSource(tmpl.src);
    }

    #! Returns @ref True if the query of a view can be given to a probe of the database to normalize it
    /** A driver that normalizes the query of a view of a schema description by making a view of it (a probe; see
        viewSourceEqualImpl()) gives the database only a query that can be nothing but one \c select or \c with
        statement: one that starts with \c select or \c with (after any opening parentheses) and has no statement
        separator (\c ";"), comment (\c "--", \c "/*" or \c "#"), dollar quote (\c "$") outside of its quoted
        literals and names, and no backslash, which can change where a literal ends (qore#6578).  A query that is
        not accepted is not given to the database: it is compared as text, so a view with it is created again by the
        alignment.

        @param src the query of the view
        @param backtick_quotes @ref True if the backtick quotes names (MySQL); otherwise it is an ordinary character

        @return @ref True if the query can be given to a probe

        @since SqlUtil 3.11.0
    */
    static bool viewProbeSourceSafe(string src, bool backtick_quotes = False) {
        # the bytes are read in UTF-8, in which the bytes of ASCII characters are only those characters
        src = convert_encoding(src, "UTF-8");
        src =~ s/\s*;\s*$//;
        trim src;
        if (src !~ /^\(*\s*(select|with)\b/i || src.find("\\") != -1) {
            return False;
        }
        # the characters that decide are ASCII, so the bytes of the query are read
        binary b = binary(src);
        int len = b.size();
        int i = 0;
        while (i < len) {
            int c = b[i];
            # a quoted literal or name: '...', "...", `...`, with a doubled quote as a quote in it
            if (c == 0x27 || c == 0x22 || (c == 0x60 && backtick_quotes)) {
                ++i;
                while (True) {
                    if (i >= len) {
                        # an unterminated quote
                        return False;
                    }
                    if (b[i] == c) {
                        if (i + 1 < len && b[i + 1] == c) {
                            i += 2;
                            continue;
                        }
                        break;
                    }
                    ++i;
                }
                ++i;
                continue;
            }
            # ";", "#", "$"
            if (c == 0x3b || c == 0x23 || c == 0x24) {
                return False;
            }
            # "--", "/*"
            if (i + 1 < len && ((c == 0x2d && b[i + 1] == 0x2d) || (c == 0x2f && b[i + 1] == 0x2a))) {
                return False;
            }
            ++i;
        }
        return True;
    }

    #! Returns the query of a view with its whitespace collapsed, trimmed and without a trailing semicolon
    /** @since SqlUtil 3.11.0
    */
    static string normalizeViewSource(string src) {
        src =~ s/\s+/ /g;
        trim src;
        src =~ s/\s*;$//;
        return src;
    }

    #! Returns the SQL that sets, changes or removes the comment of a view
    /** @param view the view
        @param comment the new comment; @ref nothing removes the comment
        @param old_comment the comment of the view in the database, if any

        @return the SQL statements

        @throw COMMENT-ERROR the driver does not support view comments

        @since SqlUtil 3.11.0
    */
    private softlist<string> getViewCommentSqlImpl(AbstractView view, *string comment, *string old_comment) {
        throw "COMMENT-ERROR", sprintf("the %y driver does not support view comments", ds.getDriverName());
    }

    private list alignCodeUnlocked(string type, hash schema_hash, code get, code make, *hash<auto> opt,
            string make_arg_type) {
        list l = ();
        hash copt = getCreationOptions();
        list<string> drv = getDriverOptionKeys();

        hash code_cache;

        # rename objects
        reference<*hash> fmap = \schema_hash{type + "_map"};
        AbstractDatabase::checkDriverOptions(\fmap, drv);
        HashIterator i(fmap);
        while (i.next()) {
            string key = i.getKey();
            auto value = i.getValue();
            if (value.typeCode() != NT_STRING)
                throw "SCHEMA-DESCRIPTION-ERROR", sprintf("%s %s value is not a string in the schema description "
                    "hash; got type %y instead (%s)", type + "_map",
                    DataProvider::AbstractDataProvider::getErrorName(key), value.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(value));

            *AbstractFunction f = get(key);
            # an object is renamed only when the target does not exist; an existing target is aligned as described
            # (issue #6729)
            if (f && !get(value)) {
                list tl = AbstractDatabase::doCallback(opt, f.getRenameSql(value), AC_Rename, type, key, NOTHING,
                    value);
                if (tl)
                    l += tl;

                # add to function cache
                f.setName(value);
                code_cache{value} = f;
            }
        }

        # create any missing functions; replace updated functions
        reference<hash> fh = \schema_hash{type + "s"};
        AbstractDatabase::checkDriverOptions(\fh, drv);
        foreach string name in (fh.keyIterator()) {
            AbstractSqlUtilBase::validateOptionIntern("SCHEMA-DESCRIPTION-ERROR", make_arg_type, \fh{name}, name, type + "s");

            # make template function
            AbstractFunction templateFunc = make(name, fh{name}, opt.(copt.keys()));

            # see if function exists
            *AbstractFunction f;
            if (code_cache{name})
                f = code_cache{name};
            else {
                f = get(name);
                if (!f) {
                    l += AbstractDatabase::doCallback(opt, templateFunc.getCreateSql(opt), AC_Create, type, name);
                    continue;
                }
            }

            if (!templateFunc.equal(f)) {
                l += AbstractDatabase::doCallback(opt, f.getDropSql(opt), AC_Drop, type, name);
                l += AbstractDatabase::doCallback(opt, templateFunc.getCreateSql(opt), AC_Create, type, name);
            } else
                AbstractDatabase::doOkCallback(opt, AC_Unchanged, type, name);
        }

        return l;
    }

    #! creates a database-specific AbstractSequence object corresponding to the arguments
    /** @par Example:
        @code{.py}
AbstractSequence seq = db.makeSequence("seq_queues");
        @endcode

        @param name the name of the sequence
        @param start the starting value of the sequence
        @param increment the increment value of the sequence
        @param end the endinf value of the sequence, omit for no ending value
        @param opts an optional hash of options for the creation of the sequence; see
        @ref AbstractDatabase::CreationOptions for common options; each driver can support additional driver-specific
        options

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw SEQUENCE-ERROR end not compatible with start and increment, increment is zero
    */
    AbstractSequence makeSequence(string name, number start = 1, number increment = 1, *softnumber end,
            *hash<auto> opts) {
        validateOptionsIntern("OPTION-ERROR", getCreationOptions(), \opts);

        # issue #4396: convert letters to lower case if necessary
        if (!opts.native_case) {
            name = name.lwr();
        }
        return makeSequenceImpl(name, start, increment, end, opts);
    }

    AbstractSequence makeSequenceFromDescription(string name, *hash<auto> sh, *hash<auto> opts) {
        validateOptionsIntern("SEQUENCE-DESCRIPTION-ERROR", getSequenceDescriptionOptions(), \sh);

        # "max" is an alias for "end"; the full description (min, cycle, cache) is applied with setDescription(),
        # so that a sequence is created with all its parameters and a second alignment proposes no SQL
        AbstractSequence seq = makeSequence(name, sh.start, sh.increment, sh.max ?? sh.end, opts);
        seq.setDescription(sh);
        return seq;
    }

    #! creates a database-specific AbstractTable object corresponding to the arguments
    /** @par Example:
        @code{.py}
AbstractTable table = db.makeTable("table", th);
        @endcode

        @param name the name of the table
        @param desc a @ref table_desc_hash "table description hash" describing the table
        @param opts an optional hash of options for the table creation string; see
        @ref SqlUtil::AbstractTable::TableOptions for common options; each driver can support additional
        driver-specific options

        @throw OPTION-ERROR invalid or unsupported option passed

        @see SqlUtil::AbstractTable::constructor()
    */
    AbstractTable makeTable(string name, hash<auto> desc, *hash<auto> opts) {
        # the method takes SQL text from the caller (a table description: native column types and default values, the
        # source of triggers and check constraints, index expressions and partition bounds), which runs on the
        # connection: code restricted from database access calls it only on an object that it created, as for
        # tryExecRaw(); the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # the SQL source of the description of code whose sandbox refuses SQL text is refused by setupTable(), which
        # this method calls for the same caller (qore#9135)
        # issue #4396: convert letters to lower case if necessary
        if (!opts.native_case) {
            name = name.lwr();
        }
        # the table is a template: the driver reads nothing from the catalog for it, but values of the connection,
        # which it shares through the template cache (issue #5584)
        Tables cache = opts.table_cache ?? new Tables();
        # the table belongs to this object's owner from its creation (qore#8977), as do the target tables that its
        # cache gets
        AbstractTable t = AbstractTable::getTable(ds, name, opts + {"template": cache, "caller_datasource": True,
            "datasource_of": self});
        t.setupTable(desc, opts + {"table_cache": cache});
        return t;
    }

    # gives the table objects of this object's connection in the given table cache that are not in the given hash of
    # its previous objects, which the schema alignment created, this object's owner (qore#8977): a backstop, as the
    # alignment creates its tables with this owner (see getAlignSql())
    private:internal passDatasourceOwnerToNewTables(Tables cache, *hash<auto> before) {
        foreach hash<auto> i in (cache.getHash().pairIterator()) {
            if (before{i.key} != i.value && i.value.usesDatasource(ds)) {
                passDatasourceOwner(i.value);
            }
        }
    }

    #! returns @ref True "True" if the database driver supports temporary tables
    /** @par Example:
        @code{.py}
if (db.supportsTempTables()) {
    AbstractTable tmp = db.createTempTable("tmp_ids", cols);
}
        @endcode

        @return @ref True "True" if the database driver supports temporary tables (i.e. supports
        @ref createTempTable()), @ref False "False" if not

        @since %SqlUtil 3.1
    */
    bool supportsTempTables() {
        return supportsTempTablesImpl();
    }

    #! creates a temporary table from an in-memory column description and returns the corresponding AbstractTable
    /** @par Example:
        @code{.py}
# on a DatasourcePool, a transaction must already be in progress on the calling thread
dsp.beginTransaction();
on_error dsp.rollback();
on_success dsp.commit();

AbstractTable tmp = db.createTempTable("tmp_ids", {"id": {"qore_type": "integer", "notnull": True}});
TempTableHelper th(tmp);
tmp.insertFromSelect(("id",), source, {"columns": "id", "where": wh});
list<auto> rows = target.selectRows({"join": join_inner(tmp, NOTHING, {"id": "id"})});
        @endcode

        The returned @ref SqlUtil::AbstractTable "AbstractTable" is constructed purely from the supplied column
        description (never from catalog introspection), so it works cleanly on database servers whose session
        temporary tables are invisible to the system catalog (e.g. MySQL, SQL Server).

        @param name the logical name of the temporary table; the driver applies any required name mangling (e.g. a
        \c "#" prefix for SQL Server, an \c "ORA$PTT_" prefix for Oracle private temporary tables, a \c "pg_temp"
        schema qualification for PostgreSQL), and the returned table object carries the physical name
        @param columns a @ref column_desc_hash "column description hash" (keyed by column name) describing the
        temporary table's columns
        @param opts an optional hash of options:
        - \c "scope": (@ref string_type "string") the temporary-table scope, either @ref SqlUtil::TT_Transaction
          (the default) or @ref SqlUtil::TT_Session
        - \c "precreated": (@ref bool_type "bool") if @ref True "True", the temporary table is assumed to already
          exist (schema-managed, e.g. an Oracle global temporary table); no runtime DDL is issued and the returned
          table is registered as already present in the database
        - \c "primary_key": (@ref hash_type "*hash") an optional primary-key description for the temporary table
        - \c "indexes": (@ref hash_type "*hash") an optional @ref index_desc_hash "index description hash" for the
          temporary table
        - \c "native_case": (@ref bool_type "bool") if @ref True "True", the name is not converted to lower case

        @return the @ref SqlUtil::AbstractTable "AbstractTable" object for the temporary table; when not
        \c "precreated", the temporary table has already been created in the database when this method returns

        @throw TEMP-TABLE-ERROR the database driver does not support temporary tables, an invalid scope was given,
        no columns were provided, or the datasource is a @ref Qore::SQL::DatasourcePool "DatasourcePool" and no
        transaction is in progress on the calling thread
        @throw OPTION-ERROR invalid or unsupported option passed

        @note when using a @ref Qore::SQL::DatasourcePool "DatasourcePool", a transaction must already be in progress
        on the calling thread (call @ref Qore::SQL::DatasourcePool::beginTransaction() first) so that the temporary
        table is created on the same pooled connection that subsequent statements will use; otherwise a
        \c TEMP-TABLE-ERROR exception is thrown immediately

        @see
        - @ref supportsTempTables()
        - @ref SqlUtil::TempTableHelper

        @since %SqlUtil 3.1
    */
    AbstractTable createTempTable(string name, hash<auto> columns, *hash<auto> opts) {
        # the method takes SQL text from the caller (a table description: native column types and default values, the
        # source of triggers and check constraints, index expressions and partition bounds), which runs on the
        # connection: code restricted from database access calls it only on an object that it created, as for
        # tryExecRaw(); the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        if (!supportsTempTables()) {
            throw "TEMP-TABLE-ERROR", sprintf("the %y driver does not support temporary tables", getDriverName());
        }
        if (!columns) {
            throw "TEMP-TABLE-ERROR", sprintf("cannot create temporary table %s: no columns were provided",
                DataProvider::AbstractDataProvider::getErrorName(name));
        }

        # a native column definition of a temporary table (a native type, a native default value or a driver block)
        # is written into the DDL as it is, and has no structured form here: code whose sandbox refuses SQL text gives
        # the columns with their Qore types only (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
            foreach hash<auto> i in (columns.pairIterator()) {
                if (i.value.typeCode() != NT_HASH) {
                    continue;
                }
                foreach string k in (TempTableNativeColumnKeys) {
                    if (i.value{k}) {
                        sqlutil_check_caller_sql_fragment(caller, "temp_table_native", i.value{k}, NOTHING,
                            sprintf("the %y key of column %y of temporary table %y", k, i.key, name));
                    }
                }
            }
        }

        string scope = opts.scope ?? TT_Transaction;
        if (scope != TT_Transaction && scope != TT_Session) {
            throw "TEMP-TABLE-ERROR", sprintf("invalid temporary table scope %s for table %s; expecting %y or %y",
                DataProvider::AbstractDataProvider::getErrorValue(scope),
                DataProvider::AbstractDataProvider::getErrorName(name), TT_Transaction, TT_Session);
        }
        bool precreated = opts.precreated ?? False;

        # deterministic transaction guard: a pooled connection is pinned to the calling thread only while a
        # transaction is in progress; without this the temporary table would be created on one pooled connection
        # and be invisible to subsequent statements executed on a different pooled connection
        if (ds instanceof DatasourcePool && !cast<DatasourcePool>(ds).currentThreadInTransaction()) {
            throw "TEMP-TABLE-ERROR", sprintf("cannot create temporary table %s: a transaction must be in progress "
                "on the calling thread when using a DatasourcePool; call DatasourcePool::beginTransaction() before "
                "creating the temporary table", DataProvider::AbstractDataProvider::getErrorName(name));
        }

        # the physical (driver-mangled) name of the temporary table
        string pname = getTempTableNameImpl(name, precreated);

        # allow the driver to adjust the column description for temporary tables (e.g. Oracle private temporary
        # tables do not support NOT NULL column constraints)
        columns = prepareTempTableColumnsImpl(columns, precreated);

        # build the table description from the in-memory column description (no catalog introspection)
        # the literal would be narrowed to the type of the column hash (e.g.
        # hash<string, hash<string, hash<string, string>>>), and adding the primary key or indexes would throw
        hash<auto!> desc = {"columns": columns};
        if (opts.primary_key) {
            desc.primary_key = opts.primary_key;
        }
        if (opts.indexes) {
            desc.indexes = opts.indexes;
        }

        # options passed through to table creation (temporary-table control keys removed)
        hash<auto> topts += (opts ?? {}) - ("scope", "precreated", "primary_key", "indexes");

        AbstractTable t = makeTable(pname, desc, topts);
        t.setTempScope(scope, precreated);

        if (precreated) {
            # schema-managed temporary table: no runtime DDL; register as already present in the database
            t.setInDb(True);
        } else {
            map ds.execRaw($1), t.getCreateSql(topts);
            t.setInDb(True);
        }
        return t;
    }

    #! creates a database-specific AbstractFunction object corresponding to the arguments
    /** @par Example:
        @code{.py}
AbstractFunction f = db.makeFunction("update_queue", src);
        @endcode

        @param name the name of the function
        @param src the database-specific source code of the function (see the database-specific documentation for
        information about the format of this parameter; generally it's simply the normal source code for the function
        required by the database)
        @param opts an optional hash of options for the creation of the function; see
        @ref AbstractDatabase::CreationOptions for common options; each driver can support additional driver-specific
        options

        @throw OPTION-ERROR invalid or unsupported option passed
    */
    AbstractFunction makeFunction(string name, string src, *hash<auto> opts) {
        # the method takes SQL text from the caller (the source of a function or a procedure, which the object that it
        # gives writes), which runs on the connection: code restricted from database access calls it only on an object
        # that it created, as for tryExecRaw(); the check is in this method itself, as it reads the frame of the method
        # that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "the source of a function");
        }
        return makeFunctionIntern(name, src, opts);
    }

    #! makeFunction() without the check of the caller, for the library's own SQL (qore#8977)
    private AbstractFunction makeFunctionIntern(string name, string src, *hash<auto> opts) {
        validateOptionsIntern("OPTION-ERROR", getCreationOptions(), \opts);

        # issue #4396: convert letters to lower case if necessary, preserving quoted literals and identifiers
        if (!opts.native_case) {
            name = sqlutil_lwr_unquoted(name);
        }
        return makeFunctionImpl(name, src, opts);
    }

    #! creates a database-specific AbstractFunction object for a stored procedure corresponding to the arguments
    /** @par Example:
        @code{.py}
AbstractFunction f = db.makeProcedure("get_queue_info", src);
        @endcode

        @param name the name of the stored procedure
        @param src the database-specific source code of the stored procedure (see the database-specific documentation
        for information about the format of this parameter; generally it's simply the normal source code for the
        stored procedure required by the database)
        @param opt an optional hash of options for the creation of the stored procedure; see
        @ref AbstractDatabase::CreationOptions for common options; each driver can support additional driver-specific
        options

        @throw OPTION-ERROR invalid or unsupported option passed
    */
    AbstractFunction makeProcedure(string name, string src, *hash<auto> opt) {
        # the method takes SQL text from the caller (the source of a function or a procedure, which the object that it
        # gives writes), which runs on the connection: code restricted from database access calls it only on an object
        # that it created, as for tryExecRaw(); the check is in this method itself, as it reads the frame of the method
        # that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "the source of a procedure");
        }
        return makeProcedureIntern(name, src, opt);
    }

    #! makeProcedure() without the check of the caller, for the library's own SQL (qore#8977)
    private AbstractFunction makeProcedureIntern(string name, string src, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getCreationOptions(), \opt);

        # issue #4396: convert letters to lower case if necessary, preserving quoted literals and identifiers
        if (!opt.native_case) {
            name = sqlutil_lwr_unquoted(name);
        }
        return makeProcedureImpl(name, src, opt);
    }

    #! drops the given function if it exists; returns @ref True "True" if the function was dropped, @ref False "False" if not
    /** @par Example:
        @code{.py}
db.dropFunctionIfExists(name);
        @endcode

        @param name the name of the function
        @param opt optional callback options; see @ref AbstractDatabase::CallbackOptions for more info

        @return @ref True "True" if the function was dropped, @ref False "False" if not

        @throw OPTION-ERROR invalid or unknown callback option
    */
    bool dropFunctionIfExists(string name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);
        *AbstractFunction f = getFunction(name);
        if (!f)
            return False;
        return doDropIntern(f.getDropSql(opt), "function", name, opt);
    }

    #! drops the given procedure if it exists; returns @ref True "True" if the procedure was dropped, @ref False "False" if not
    /** @par Example:
        @code{.py}
db.dropProcedureIfExists(name);
        @endcode

        @param name the name of the procedure
        @param opt optional callback options; see @ref AbstractDatabase::CallbackOptions for more info

        @return @ref True "True" if the procedure was dropped, @ref False "False" if not

        @throw OPTION-ERROR invalid or unknown callback option
    */
    bool dropProcedureIfExists(string name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);
        *AbstractFunction f = getProcedure(name);
        if (!f)
            return False;
        return doDropIntern(f.getDropSql(opt), "procedure", name, opt);
    }

    #! drops the given sequence if it exists; returns @ref True "True" if the sequence was dropped, @ref False "False" if not
    /** @par Example:
        @code{.py}
db.dropSequenceIfExists(name);
        @endcode

        @param name the name of the sequence
        @param opt optional callback options; see @ref AbstractDatabase::CallbackOptions for more info

        @return @ref True "True" if the sequence was dropped, @ref False "False" if not

        @throw OPTION-ERROR invalid or unknown callback option
    */
    bool dropSequenceIfExists(string name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);
        *AbstractSequence seq = getSequence(name);
        if (!seq)
            return False;
        return doDropIntern(seq.getDropSql(opt), "sequence", name, opt);
    }

    #! drops the given view if it exists; returns @ref True "True" if the view was dropped, @ref False "False" if not
    /** @par Example:
        @code{.py}
db.dropViewIfExists(name);
        @endcode

        @param name the name of the view
        @param opt optional callback options; see @ref AbstractDatabase::CallbackOptions for more info

        @return @ref True "True" if the view was dropped, @ref False "False" if not

        @throw OPTION-ERROR invalid or unknown callback option
    */
    bool dropViewIfExists(string name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);
        *AbstractView obj = getView(name);
        if (!obj)
            return False;
        return doDropIntern(obj.getDropSql(opt), "view", name, opt);
    }

    #! drops the given table if it exists; returns @ref True "True" if the table was dropped, @ref False "False" if not
    /** @par Example:
        @code{.py}
db.dropTableIfExists(name);
        @endcode

        @param name the name of the table
        @param opt optional callback options; see @ref AbstractDatabase::CallbackOptions for more info

        @return @ref True "True" if the table was dropped, @ref False "False" if not

        @throw OPTION-ERROR invalid or unknown callback option
    */
    bool dropTableIfExists(string name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);
        *AbstractTable obj = getTable(name);
        if (!obj)
            return False;
        obj.drop(opt);
        return True;
    }

    #! returns the SQL require to drop the given function if it exists or @ref nothing if the named function does not exist
    /** @par Example:
        @code{.py}
string sql = db.getDropFunctionSqlIfExists(name);
        @endcode

        @param name the name of the function
        @param opt optional callback options; see @ref AbstractDatabase::CallbackOptions for more info

        @return the SQL require to drop the given function if it exists or @ref nothing if the named function does not exist

        @throw OPTION-ERROR invalid or unknown callback option
    */
    *string getDropFunctionSqlIfExists(string name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);
        *AbstractFunction f = getFunction(name);
        if (!f)
            return;
        # the SQL, given to the callbacks of the options
        return AbstractDatabase::doCallback(opt, f.getDropSql(opt), AC_Drop, "function", name);
    }

    #! returns the SQL require to drop the given procedure if it exists or @ref nothing if the named procedure does not exist
    /** @par Example:
        @code{.py}
string sql = db.getDropProcedureSqlIfExists(name);
        @endcode

        @param name the name of the procedure
        @param opt optional callback options; see @ref AbstractDatabase::CallbackOptions for more info

        @return the SQL require to drop the given procedure if it exists or @ref nothing if the named procedure does not exist

        @throw OPTION-ERROR invalid or unknown callback option
    */
    *string getDropProcedureSqlIfExists(string name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);
        *AbstractFunction f = getProcedure(name);
        if (!f)
            return;
        # the SQL, given to the callbacks of the options
        return AbstractDatabase::doCallback(opt, f.getDropSql(opt), AC_Drop, "procedure", name);
    }

    #! returns the SQL require to drop the given sequence if it exists or @ref nothing if the named sequence does not exist
    /** @par Example:
        @code{.py}
string sql = db.getDropSequenceSqlIfExists(name);
        @endcode

        @param name the name of the sequence
        @param opt optional callback options; see @ref AbstractDatabase::CallbackOptions for more info

        @return the SQL require to drop the given sequence if it exists or @ref nothing if the named sequence does not exist

        @throw OPTION-ERROR invalid or unknown callback option
    */
    *string getDropSequenceSqlIfExists(string name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);
        *AbstractSequence obj = getSequence(name);
        if (!obj)
            return;
        # the SQL, given to the callbacks of the options
        return AbstractDatabase::doCallback(opt, obj.getDropSql(opt), AC_Drop, "sequence", name);
    }

    #! returns the SQL require to drop the given table if it exists or @ref nothing if the named table does not exist
    /** @par Example:
        @code{.py}
string sql = db.getDropTableSqlIfExists(name);
        @endcode

        @param name the name of the table
        @param opt optional callback options; see @ref AbstractDatabase::CallbackOptions for more info

        @return the SQL require to drop the given table if it exists or @ref nothing if the named table does not exist

        @throw OPTION-ERROR invalid or unknown callback option
    */
    *list<auto> getDropTableSqlIfExists(string name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropSchemaOptions(), \opt);
        *AbstractTable t = getTable(name);
        if (!t)
            return;
        return t.getDropSql(opt);
    }

    doDropSql(*softlist l, string type, string name, *hash<auto> opt) {
        if (l)
            AbstractDatabase::doCallback(opt, l, AC_Drop, type, name);
    }

    bool doDrop(*softlist l, string type, string name, *hash<auto> opt) {
        # the method takes SQL text from the caller (SQL statements, which it runs), which runs on the connection: code
        # restricted from database access calls it only on an object that it created, as for tryExecRaw(); the check is
        # in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "SQL statements to execute");
        }
        return doDropIntern(l, type, name, opt);
    }

    #! doDrop() without the check of the caller, for the library's own SQL (qore#8977)
    private bool doDropIntern(*softlist l, string type, string name, *hash<auto> opt) {
        if (l) {
            AbstractDatabase::doCallback(opt, l, AC_Drop, type, name);
            on_success ds.commit();
            on_error ds.rollback();
            map ds.execRaw($1), l;
            return True;
        }
        return False;
    }

    #! returns a list of SQL strings that can be used to update a function in the database to the function definition passed as an argument
    /** @par Example:
        @code{.py}
list l = db.getAlignFunctionSql(f);
        @endcode

        @param f the template or target version of the function to compare to the database version
        @param opt an optional hash of options for the generation of the SQL strings; see @ref AbstractDatabase::CreationOptions for common options; each driver can support additional driver-specific options

        @return a list of SQL strings that can be used to update a function in the database to the function definition passed as an argument

        @throw OPTION-ERROR invalid or unsupported option passed
        */
    list<auto> getAlignFunctionSql(AbstractFunction f, *hash<auto> opt) {
        # the method takes SQL text from the caller (a schema description or a function object: the source of views,
        # functions, procedures, types, packages, triggers and check constraints, native column types, index expressions
        # and partition bounds, which the alignment writes, and that some drivers run on the connection to compare
        # them), which runs on the connection: code restricted from database access calls it only on an object that it
        # created, as for tryExecRaw(); the check is in this method itself, as it reads the frame of the method that
        # calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "the source of a function");
        }
        validateOptionsIntern("OPTION-ERROR", getAlignSchemaOptions(), \opt);

        *AbstractFunction of = getFunctionImpl(f.name);

        list l = ();

        if (!of) {
            l += AbstractDatabase::doCallback(opt, f.getCreateSql(opt), AC_Create, "function", f.name);
        } else if (!of.equal(f)) {
            l += AbstractDatabase::doCallback(opt, of.getDropSql(opt), AC_Drop, "function", f.name);
            l += AbstractDatabase::doCallback(opt, of.getCreateSql(opt), AC_Create, "function", f.name);
        } else
            AbstractDatabase::doOkCallback(opt, AC_Unchanged, "function", f.name);

        return l;
    }

    #! returns a list of SQL strings that can be used to update a stored procedure in the database to the stored procedure definition passed as an argument
    /** @par Example:
        @code{.py}
list l = db.getAlignProcedureSql(f);
        @endcode

        @param f the template or target version of the stored procedure to compare to the database version
        @param opt an optional hash of options for the generation of the SQL strings; see @ref AbstractDatabase::CreationOptions for common options; each driver can support additional driver-specific options

        @return a list of SQL strings that can be used to update a stored procedure in the database to the stored procedure definition passed as an argument

        @throw OPTION-ERROR invalid or unsupported option passed
        */
    list<auto> getAlignProcedureSql(AbstractFunction f, *hash<auto> opt) {
        # the method takes SQL text from the caller (a schema description or a function object: the source of views,
        # functions, procedures, types, packages, triggers and check constraints, native column types, index expressions
        # and partition bounds, which the alignment writes, and that some drivers run on the connection to compare
        # them), which runs on the connection: code restricted from database access calls it only on an object that it
        # created, as for tryExecRaw(); the check is in this method itself, as it reads the frame of the method that
        # calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "the source of a procedure");
        }
        *AbstractFunction of = getProcedureImpl(f.name);

        list l = ();

        if (!of)
            l += f.getCreateSql(opt);
        else if (!of.equal(f)) {
            l += of.getDropSql(opt);
            l += f.getCreateSql(opt);
        }

        return l;
    }

    #! returns an AbstractTable argument for the given table name or @ref nothing if the table cannot be found
    /** @par Example:
        @code{.py}
*AbstractTable table = db.getTable("queues");
        @endcode

        @param name the uniquely-identifying name of the table to retrieve

        @return an AbstractTable argument for the given table name or @ref nothing if the table cannot be found
        */
    final *AbstractTable getTable(string name) {
        AbstractTable t = getTableImpl(name);
        # a table of this object's connection belongs to this object's owner (qore#8977), whichever driver created it
        if (t.usesDatasource(ds)) {
            passDatasourceOwner(t);
        }
        return t.checkExistence() ? t : NOTHING;
    }

    #! returns an AbstractTable object for the given table name, which may not exist; for getTable()
    /** A driver reimplements it to create the table with options of its own; getTable() gives the table this object's
        owner and checks that it exists

        @param name the uniquely-identifying name of the table

        @return the table object, created on this object's connection

        @since %SqlUtil 3.12.0
    */
    private AbstractTable getTableImpl(string name) {
        return AbstractTable::getTable(ds, name, {"datasource_of": self});
    }

    #! returns an AbstractSequence argument for the given sequence name or @ref nothing if the sequence cannot be found
    /** @par Example:
        @code{.py}
*AbstractSequence seq = db.getSequence("seq_queues");
        @endcode

        The returned sequence's @ref SqlUtil::AbstractSequence::ownership "ownership" describes a standalone
        sequence or identifies its owning column. It is @ref nothing when the driver cannot determine ownership.
        Its @ref SqlUtil::AbstractSequence::data_type "data_type" gives the native sequence type where available.
        PostgreSQL distinguishes identity and owned sequences (including serial columns) from standalone sequences.
        Oracle gives identity ownership when the identity sequence name and the owning column are visible.
        Firebird lists user sequences and can describe an identity generator by its catalog name.
        SQL Server sequences and MySQL's emulated sequences are standalone. PostgreSQL and SQL Server report
        the declared sequence type.

        @param name the uniquely-identifying name of the sequence to retrieve

        @return an AbstractSequence argument for the given sequence name or @ref nothing if the sequence cannot be found
        */
    *AbstractSequence getSequence(string name) {
        return getSequenceImpl(name);
    }

    #! returns an AbstractFunction argument for the given function name or @ref nothing if the function cannot be found
    /** @par Example:
        @code{.py}
*AbstractFunction f = db.getFunction("update_queue");
        @endcode

        @param name the uniquely-identifying name of the function to retrieve

        @return an AbstractFunction argument for the given function name or @ref nothing if the function cannot be found

        @note for databases that support overloaded functions, the arguments must be passed in parentheses after the name to match overloaded functions properly
        */
    *AbstractFunction getFunction(string name) {
        return getFunctionImpl(name);
    }

    #! returns an AbstractFunction argument for the given stored procedure name or @ref nothing if the stored procedure cannot be found
    /** @par Example:
        @code{.py}
*AbstractFunction f = db.getProcedure("update_queue");
        @endcode

        @param name the uniquely-identifying name of the stored procedure to retrieve

        @return an AbstractFunction argument for the given stored procedure name or @ref nothing if the stored procedure cannot be found

        @note for databases that support overloaded stored procedures, the arguments must be passed in parentheses after the name to match overloaded stored procedures properly
        */
    *AbstractFunction getProcedure(string name) {
        return getProcedureImpl(name);
    }

    #! returns an AbstractView argument for the given view name or @ref nothing if the view cannot be found
    /** @par Example:
        @code{.py}
*AbstractFunction f = db.getView("my_view");
        @endcode

        @param name the uniquely-identifying name of the view to retrieve

        @return an AbstractView argument for the given view name or @ref nothing if the sview cannot be found
        */
    *AbstractView getView(string name) {
        return getViewImpl(name);
    }

    #! returns the next value in the given sequence
    /** @par Example:
        @code{.py}
number n = db.getNextSequenceValue("seq_customers");
        @endcode

        @param name the name of the sequence

        @return the next value in the given sequence
    */
    int getNextSequenceValue(string name) {
        return getNextSequenceValueImpl(name);
    }

    #! returns the last value issued for the given sequence in the current session
    /** @par Example:
        @code{.py}
number n = db.getCurrentSequenceValue("seq_customers");
        @endcode

        @param name the name of the sequence

        @return the last value issued for the given sequence in the current session
    */
    int getCurrentSequenceValue(string name) {
        return getCurrentSequenceValueImpl(name);
    }

    #! returns an SQL string corresponding to the list of commands in the argument
    /** @par Example:
        @code{.py}
string sql = t.getSqlFromList(list);
        @endcode

        @param l a list of SQL commands

        @return an SQL string corresponding to the list of commands in the argument
    */
    string getSqlFromList(list l) {
        return getCreateSqlImpl(l);
    }

    #! returns @ref True "True" if the database supports sequences
    bool supportsSequences() {
        return supportsSequencesImpl();
    }

    #! returns @ref True "True" if the database supports named types
    bool supportsTypes() {
        return supportsTypesImpl();
    }

    #! returns @ref True "True" if the database supports packages
    bool supportsPackages() {
        return supportsPackagesImpl();
    }

    #! returns the set of schema export section names supported by this database driver
    /** The base implementation returns \c {"tables": True, "sequences": True, "views": True}.
        Driver subclasses override @ref getExportSectionsImpl() to declare every section they can export
        (such as \c "types", \c "functions", \c "procedures", \c "packages", \c "materialized_views").

        @return a hash mapping each supported export section name to @ref True "True"
    */
    hash<string, bool> getExportSections() {
        return getExportSectionsImpl();
    }

    #! returns @ref True "True" if the database supports materialized views
    /** A database that supports materialized views lists them with listMaterializedViews()

        @par Example:
        @code{.py}
if (db.supportsMaterializedViews()) {
    printf("materialized views: %y\n", db.listMaterializedViews());
}
        @endcode

        @return @ref True "True" if the database supports materialized views; the base implementation returns
        @ref False "False", PostgreSQL and Oracle return @ref True "True"

        @since SqlUtil 3.11.0
    */
    bool supportsMaterializedViews() {
        return supportsMaterializedViewsImpl();
    }

    #! returns a list of string materialized view names in the database
    /** @return a sorted list of the names of the materialized views visible to the connection, named as for
        listTables(); the base implementation returns an empty list, as a database that does not support
        materialized views (see supportsMaterializedViews()) has none

        @since SqlUtil 3.11.0 this method is available for every database; before, only the PostgreSQL and Oracle
        modules provided it
    */
    list<string> listMaterializedViews() {
        return ();
    }

    #! refreshes the stored data of a materialized view
    /** @par Example:
        @code{.py}
db.refreshMaterializedView("mv_sales_by_region", {"concurrent": True});
        @endcode

        The options a database supports are given by getMaterializedViewRefreshOptions():
        - PostgreSQL:
          - \c concurrent: (bool) refreshes with <tt>REFRESH MATERIALIZED VIEW CONCURRENTLY</tt>, which does not block
            readers of the materialized view; the materialized view must have a unique index that uses only column
            names and has no \c WHERE clause, and it must already be populated.  Without it, the refresh locks the
            materialized view against reads until the transaction ends
        - Oracle:
          - \c method: (string) the refresh method: \c "complete", \c "fast" (incremental, with materialized view
            logs) or \c "force" (fast if possible, otherwise complete); the default is \c "force"
          - \c atomic_refresh: (bool) if @ref True "True" (the default), the materialized view is refreshed in one
            transaction; if @ref False "False", a complete refresh may truncate the materialized view first, which is
            faster, but readers see it empty until the refresh completes

        Transactions:
        - PostgreSQL: the refresh is transactional: when the calling thread is in a transaction, the refresh is
          part of it and is committed or rolled back with it; otherwise it is committed when it succeeds and rolled
          back when it fails
        - Oracle: \c DBMS_MVIEW.REFRESH commits implicitly, before and after the refresh, so a refresh is refused
          when the calling thread is in a transaction, as it would commit the caller's work; otherwise the
          transaction lock is released when the refresh ends

        @param name the name of the materialized view, as listMaterializedViews() lists it
        @param opts refresh options; see above and getMaterializedViewRefreshOptions()

        @throw MATERIALIZED-VIEW-ERROR the database does not support materialized views, the materialized view does
        not exist, an option is invalid, or the refresh cannot be made (for example a concurrent refresh of a
        materialized view without a suitable unique index on PostgreSQL, or a refresh in a transaction on Oracle)

        @since SqlUtil 3.11.0
    */
    refreshMaterializedView(string name, *hash<auto> opts) {
        if (!supportsMaterializedViews()) {
            throw "MATERIALIZED-VIEW-ERROR", sprintf("%s: database driver %y does not support materialized views; "
                "cannot refresh %s", getDatasourceDesc(), ds.getDriverName(),
                DataProvider::AbstractDataProvider::getErrorName(name));
        }
        validateOptionsIntern("MATERIALIZED-VIEW-ERROR", getMaterializedViewRefreshOptions(), \opts);
        if (!inlist(name, listMaterializedViews())) {
            # a name that is not valid in its encoding is described (qore#9006)
            throw "MATERIALIZED-VIEW-ERROR", sprintf("%s: materialized view %s does not exist; known materialized "
                "views: %y", getDatasourceDesc(), DataProvider::AbstractDataProvider::getErrorName(name),
                listMaterializedViews());
        }
        refreshMaterializedViewImpl(name, opts);
    }

    #! returns the options of refreshMaterializedView() that the database supports
    /** @return a hash of option names and their @ref Qore::Type "type" codes; empty for a database without
        materialized views

        @since SqlUtil 3.11.0
    */
    hash<auto> getMaterializedViewRefreshOptions() {
        return {};
    }

    #! returns a list of string table names in the database
    /** @return a sorted list of the names of the tables visible to the connection; a name is qualified with a
        schema only where the connection would otherwise resolve it in another schema

        @note the tables listed are scoped by the driver to the schema(s) in which the connection resolves
        unqualified names: Oracle lists the tables of the connection's own schema (plus tables reachable through
        the user's synonyms), MySQL the tables of the connection's database, and PostgreSQL the tables of the
        schemas in the connection's \c search_path, where a table outside <tt>current_schema()</tt> is listed as
        \c "schema.table" (see the PgsqlSqlUtilBase module's "Schema Scope of Object Names" section)
    */
    list<string> listTables() {
        return sort(listTablesImpl());
    }

    #! returns an iterator listing the string table names in the database
    /** the tables are those listed by listTables()
    */
    Qore::ListIterator<string> tableIterator() {
        return sort(listTablesImpl()).iterator();
    }

    #! returns a list of string function names in the database
    list<string> listFunctions() {
        return sort(listFunctionsImpl());
    }

    #! returns an iterator listing the string function names in the database
    Qore::ListIterator<string> functionIterator() {
        return sort(listFunctionsImpl()).iterator();
    }

    #! returns a list of string procedure names in the database
    list<string> listProcedures() {
        return sort(listProceduresImpl());
    }

    #! returns an iterator listing the string procedure names in the database
    Qore::ListIterator<string> procedureIterator() {
        return sort(listProceduresImpl()).iterator();
    }

    #! returns a list of string sequence names in the database
    list<string> listSequences() {
        return sort(listSequencesImpl());
    }

    #! returns an iterator listing the string sequence names in the database
    Qore::ListIterator<string> sequenceIterator() {
        return sort(listSequencesImpl()).iterator();
    }

    #! returns a list of string view names in the database
    list<string> listViews() {
        return sort(listViewsImpl());
    }

    #! returns an iterator listing the string view names in the database
    Qore::ListIterator<string> viewIterator() {
        return sort(listViewsImpl()).iterator();
    }

    #! returns a sorted list of tablespace names in the database, or @ref nothing if tablespaces do not apply
    /** @par Example:
        @code{.py}
*list<string> spaces = db.listTablespaces();
if (exists spaces) {
    printf("tablespaces: %y\n", spaces);
}
        @endcode

        Returns the tablespace names visible to the connection (or the database's equivalent storage unit).
        Note that visibility differs by engine: Oracle reports tablespaces usable by the connected user
        (\c user_tablespaces), PostgreSQL reports every cluster tablespace in \c pg_catalog.pg_tablespace
        (including \c pg_global and tablespaces without \c CREATE privilege), and SQL Server reports every
        filegroup of the current database (\c sys.filegroups):
        - PostgreSQL: all cluster tablespace names from \c pg_catalog.pg_tablespace (including \c pg_global
          and tablespaces on which the connected role has no \c CREATE privilege)
        - Oracle: tablespace names usable by the connected user from \c user_tablespaces (matching
          \c dba_tablespaces for DBA users without requiring extra dictionary privileges; honors the
          \c native_case option like @ref listTables())
        - SQL Server: database filegroup names from \c sys.filegroups (SQL Server's equivalent of tablespaces)
        - SQLite3, Firebird, and Sybase ASE: returns @ref nothing ("not applicable") so callers can skip
          tablespace validation instead of failing
        - MySQL/MariaDB: returns @ref nothing ("not applicable") as a current limitation because
          @ref mysqlsqlutilintro "MysqlSqlUtil" DDL does not place tables in tablespaces (even on MySQL 8
          instances that support InnoDB general tablespaces)

        @return a sorted list of tablespace names, or @ref nothing if tablespaces are not applicable to this database

        @see tablespaceExists()

        @since SqlUtil 3.12.0
    */
    *list<string> listTablespaces() {
        # enforce DOM_DATABASE consistently even on drivers whose implementation returns NOTHING without querying
        ds.getDriverName();
        *list<string> l = listTablespacesImpl();
        return exists l ? sort(l) : NOTHING;
    }

    #! returns @ref True if the named tablespace exists, @ref False if it does not, or @ref nothing if tablespaces do not apply
    /** @par Example:
        @code{.py}
*bool ok = db.tablespaceExists(opt.data_tablespace);
if (ok === False) {
    throw "TABLESPACE-ERROR", sprintf("tablespace %y does not exist", opt.data_tablespace);
}
# ok === NOTHING means tablespaces do not apply to this database; skip validation
        @endcode

        Performs a read-only, parameterized catalog check using the database's DDL identifier-folding and quoting
        rules so the result matches what DDL such as <tt>CREATE TABLE ... TABLESPACE</tt> resolves.
        Note that "exists" reflects each engine's catalog scope: Oracle checks tablespaces usable by the connected
        user (\c user_tablespaces), PostgreSQL checks all cluster tablespaces in \c pg_catalog.pg_tablespace
        (including \c pg_global and tablespaces without \c CREATE privilege), and SQL Server checks database
        filegroups in \c sys.filegroups:
        - PostgreSQL: queries \c pg_catalog.pg_tablespace (all cluster tablespaces, including \c pg_global and
          tablespaces without \c CREATE privilege); a double-quoted name (<tt>"MyTs"</tt>, with doubled
          inner quotes unescaped) is matched case-sensitively as given; an unquoted regular non-reserved identifier
          folds ASCII <tt>A-Z</tt> to lowercase; an unquoted reserved word or name containing special characters is
          matched case-sensitively as \c PgsqlSqlUtilBase quotes it in DDL
        - Oracle: queries \c user_tablespaces (accessible to every role without extra privileges and scoped to
          tablespaces usable by the connected user); a double-quoted name (<tt>"USERS"</tt>) is matched
          case-sensitively as given (inner double quotes are rejected); an unquoted name folds to uppercase
        - SQL Server: queries \c sys.filegroups using the database's collation; <tt>[...]</tt> and <tt>"..."</tt>
          delimiters are unwrapped matching filegroup DDL
        - SQLite3, Firebird, and Sybase ASE: returns @ref nothing ("not applicable") so callers can skip validation
        - MySQL/MariaDB: returns @ref nothing ("not applicable") as a current limitation because
          @ref mysqlsqlutilintro "MysqlSqlUtil" DDL does not place tables in tablespaces (even on MySQL 8
          instances that support InnoDB general tablespaces)

        @param name the tablespace name as it would be used in DDL (quoted or unquoted)

        @return @ref True if the tablespace exists, @ref False if it does not, or @ref nothing if tablespaces are
        not applicable to this database

        @throw IDENTIFIER-ERROR the name is empty, contains a NUL character, is invalid in its encoding, or uses
        invalid identifier quoting for the target database

        @see listTablespaces()

        @since SqlUtil 3.12.0
    */
    *bool tablespaceExists(string name) {
        AbstractDatabase::checkTablespaceName(name, ds.getDriverName());
        return tablespaceExistsImpl(name);
    }

    #! validates that a tablespace name is valid in its encoding, non-empty, and has no NUL character
    private:internal static checkTablespaceName(string name, string driver) {
        try {
            # convert to another encoding so invalid byte sequences / lone surrogates are always detected
            string check = convert_encoding(name, name.encoding() == "UTF-8" ? "UTF-16BE" : "UTF-8");
            remove check;
        } catch (hash<ExceptionInfo> ex) {
            throw "IDENTIFIER-ERROR", sprintf("%s: tablespace name %s is not valid in its encoding (%s): %s: %s",
                driver, DataProvider::AbstractDataProvider::getErrorName(name), name.encoding(), ex.err, ex.desc);
        }
        AbstractSqlUtilBase::checkIdentifier(name, driver);
    }

    #! Rebuild an index in the DB
    /** See @ref dba_indexes
        @param name an index name
        @param options an optional database-specific option hash

        @return bool True if the index was rebuild, False it it was left untouched

        @throw REBUILD-INDEX-ERROR in case of MySQL or in case of wrong options given

        @since %SqlUtil 1.2
        */
    bool rebuildIndex(string name, *hash<auto> options) {
        validateOptionsIntern("REBUILD-INDEX-ERROR", getRebuildIndexOptions(), \options);
        return rebuildIndexImpl(name, options);
    }

    #! Rebuild an index in the DB
    /** See @ref dba_indexes
        @param index an AbstractIndex object
        @param options an optional database-specific option hash

        @throw REBUILD-INDEX-ERROR in case of MySQL or in case of wrong options given

        @since %SqlUtil 1.2
        */
    bool rebuildIndex(AbstractIndex index, *hash<auto> options) {
        validateOptionsIntern("REBUILD-INDEX-ERROR", getRebuildIndexOptions(), \options);
        return rebuildIndexImpl(index.name, options);
    }

    #! Compute database statistics
    /** See @ref dba_statistics
        @param options an optional database-specific option hash

        @throw COMPUTE-STATISTICS-ERROR in case of wrong options given

        @since %SqlUtil 1.2
        */
    computeStatistics(*hash<auto> options) {
        validateOptionsIntern("COMPUTE-STATISTICS-ERROR", getComputeStatisticsOptions(), \options);
        computeStatisticsImpl(options);
    }

    #! Reclaim taken but unused space in the DB
    /** See @ref dba_space_management
        @param options an optional database-specific option hash

        @throw RECLAIM-SPACE-ERROR in case of wrong options given

        @since %SqlUtil 1.2
        */
    reclaimSpace(*hash<auto> options) {
        validateOptionsIntern("RECLAIM-SPACE-ERROR", getReclaimSpaceOptions(), \options);
        reclaimSpaceImpl(options);
    }

    #! Get the current database physical size in bytes.
    /** @return int with size or -1 in case there is no implementation
                available.

        @note value returned from this method is subject of particular
                DBMS implementation. Value can be calculated eg. by a block
                size, extents usage etc. Please refer your DBMS documentation.

        @since %SqlUtil 1.5.2
    */
    int getPhysicalSize() {
        return getPhysicalSizeImpl();
    }

    #! Get the physical size of a database schema in bytes.
    /** The result includes physical table, partition, materialized-view, index,
        TOAST/overflow, and sequence storage according to the driver-specific
        implementation. Logical objects without physical storage, such as
        ordinary views, are not included.

        @param schema the database schema to measure

        @return the schema size in bytes, or \c -1 when the driver does not
            implement schema-level physical measurement

        @throw SCHEMA-NOT-FOUND @p schema is empty, or, when the driver implements
            schema-level physical measurement, @p schema does not exist; drivers
            without an implementation return \c -1 without checking whether the
            schema exists

        @note Each physical object is counted once. In particular, driver
            implementations must not add index or overflow storage separately
            when it is already included in a table total.

        @par Example
        @code
        Database db(datasource);
        int tenant_bytes = db.getSchemaPhysicalSize("tenant_42");
        @endcode

        @since %SqlUtil 3.2.0
    */
    int getSchemaPhysicalSize(string schema) {
        if (!schema) {
            throw "SCHEMA-NOT-FOUND", "the schema name cannot be empty";
        }
        return getSchemaPhysicalSizeImpl(schema);
    }

    #! Get the physical size in bytes of the schema that unqualified names resolve to on this connection
    /** This is the schema in which the connection finds the tables, views and other objects that are named without
        a schema; it measures the same storage as @ref getSchemaPhysicalSize() for that schema.  Unlike
        @ref getPhysicalSize(), which measures the whole database and can be expensive on a large one, only the
        current schema is measured.

        The current schema is:
        - PostgreSQL: the first existing schema in the connection's \c search_path (\c current_schema()), so the
          login role's \c search_path is respected
        - Oracle: the schema of the user that the connection is logged in as; when the session's current schema
          has been changed to another one (<tt>alter session set current_schema</tt>), that schema is measured if
          the user can read \c dba_segments, otherwise \c -1 is returned
        - MySQL and MariaDB: the current database (\c database())
        - Microsoft SQL Server: the default schema of the connection's user (\c SCHEMA_NAME())

        @return the size of the current schema in bytes, \c 0 for an empty schema, or \c -1 when the driver does
        not support measuring the current schema or the connection has no current schema

        @note as with the other physical size methods, the value is determined by the database's own accounting of
        its storage (pages, extents or segments); on MySQL and MariaDB it comes from table statistics, which the
        server may cache

        @par Example
        @code
        Database db(datasource);
        int bytes = db.getCurrentSchemaPhysicalSize();
        @endcode

        @since %SqlUtil 3.11.0
    */
    int getCurrentSchemaPhysicalSize() {
        return getCurrentSchemaPhysicalSizeImpl();
    }

    #! Returns @ref True if the driver requires a scale to support decimal values in numeric or decimal columns
    /** @return @ref True if the driver requires a scale to support decimal values in numeric or decimal columns

        @since %SqlUtil 1.7.5
    */
    bool requiresScale() {
        return False;
    }

    #! Returns the maximum precision for numeric or decimal columns
    /** @return -1 means, no maximum

        @since %SqlUtil 1.7.5
    */
    int getMaximumPrecision() {
        return -1;
    }

    private validateOptionsIntern(string err, hash<auto> ropt, reference<hash> opt) {
        # the masked description of the datasource: the database name is not shown (issue #6988)
        AbstractSqlUtilBase::validateOptionsIntern(err, ropt, \opt, dsdesc);
    }

    private validateOptionsIntern(string err, hash<auto> ropt, reference<hash> opt, string tag) {
        AbstractSqlUtilBase::validateOptionsIntern(err, ropt, \opt, tag);
    }

    /** @throw DATABASE-DRIVER-ERROR the database driver cannot supply a database object
    */
    static AbstractDatabase getDatabase(AbstractDatasource nds, *hash<auto> opts) {
        string drv;
        string mn = AbstractDatabase::loadModule(nds, \drv);

        if (opts) {
            AbstractDatabase::checkDriverOptions(\opts,
                AbstractSqlUtilBase::getDatasourceDriverOptionKeys(nds));
        }

        # try to get AbstractDatabase object
        try {
            return call_function(mn + "::" + "get_database", nds, opts);
        } catch (hash<ExceptionInfo> ex) {
            throw "DATABASE-DRIVER-ERROR", sprintf("%s: error retrieving AbstractDatabase object for driver %y: %s: "
                "%s", get_ex_pos(ex), drv, ex.err, ex.desc);
        }
    }

    static string loadModule(AbstractDatasource nds, *reference<string> drv) {
        # get Qore driver name
        string qname = nds.getDriverName();
        try {
            drv = nds.getDriverRealName();
        } catch (hash<ExceptionInfo> ex) {
            # a driver name that is not valid in its encoding is described (a custom datasource; qore#9006)
            rethrow "DATABASE-DRIVER-ERROR", sprintf("cannot determine real driver name through the %s driver: %s: "
                "%s", DataProvider::AbstractDataProvider::getErrorName(qname), ex.err, ex.desc);
        }

        # generate module and module namespace name
        string mn = qname[0].upr() + qname.substr(1);
        if (drv != qname) {
            # convert to lower case and remove everything but the first word
            drv =~ tr/A-Z/a-z/;
            drv =~ s/ .*//;
            mn += drv[0].upr() + drv.substr(1);
        }
        mn += "SqlUtil";

        # try to load module
        try {
            load_module(mn);
        } catch (hash<ExceptionInfo> ex) {
            # a driver name that is not valid in its encoding is described (a custom datasource; the loader's
            # message escapes the bytes of the module name made from it; qore#9006)
            throw "DATABASE-DRIVER-ERROR", sprintf("%s: no support for driver %s yet: %s: %s", get_ex_pos(ex),
                DataProvider::AbstractDataProvider::getErrorName(drv), ex.err, ex.desc);
        }
        return mn;
    }

    #! Returns an AbstractDatabase object for the database that the given connection string names
    /** @param dsstr the datasource connection string
        @param opts the database options

        @note this variant is in the \c DATABASE @ref functional_domain_constants "functional domain": code that is
        restricted with @ref Qore::PO_NO_DATABASE "PO_NO_DATABASE" cannot call it, also not through other code
        (since SqlUtil 3.11.0)

        @throw PERMISSION-DENIED the calling code is restricted from the \c DATABASE domain (since SqlUtil 3.11.0)
    */
    static AbstractDatabase getDatabase(string dsstr, *hash<auto> opts) [dom=DATABASE] {
        check_caller_database();
        check_caller_raw_datasource();
        Datasource nds(dsstr);
        return AbstractDatabase::getDatabase(nds, opts);
    }

    #! Returns an AbstractDatabase object for the database that the given datasource configuration names
    /** @param dsh the datasource configuration
        @param opts the database options

        @note this variant is in the \c DATABASE @ref functional_domain_constants "functional domain": code that is
        restricted with @ref Qore::PO_NO_DATABASE "PO_NO_DATABASE" cannot call it, also not through other code
        (since SqlUtil 3.11.0)

        @throw PERMISSION-DENIED the calling code is restricted from the \c DATABASE domain (since SqlUtil 3.11.0)
    */
    static AbstractDatabase getDatabase(hash<auto> dsh, *hash<auto> opts) [dom=DATABASE] {
        check_caller_database();
        check_caller_raw_datasource();
        Datasource nds(dsh);
        return AbstractDatabase::getDatabase(nds, opts);
    }

    #! applies the driver-specific options under the given keys, in order, and removes the \c "driver" key
    /** @param h the description or options; the hash under each key of \a drv in its \c "driver" hash is added to
        it, so that the options under a later key take precedence
        @param drv the keys of the driver-specific options to apply, in order; see
        @ref SqlUtil::AbstractSqlUtilBase::getDriverOptionKeys() "getDriverOptionKeys()"

        @since SqlUtil 3.11.0 accepts a list of keys
    */
    static checkDriverOptions(reference<hash<auto>> h, softlist<string> drv) {
        if (h.driver) {
            # a copy that takes values of any type: the hash may be narrowed (ex: hash<string, hash<auto>> for the
            # columns of a description), and an option of another type could not be added to it
            hash<auto> nh = {} + h;
            foreach string key in (drv) {
                if (h.driver{key}) {
                    nh += h.driver{key};
                }
            }
            h = nh;
            delete h.driver;
        }
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getDatabaseOptions() {
        return DatabaseOptions;
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getCallbackOptions() {
        return CallbackOptions;
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getCreationOptions() {
        return CreationOptions;
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getCacheOptions() {
        return CacheOptions;
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getAlignSchemaOptions() {
        return AlignSchemaOptions;
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getDropSchemaOptions() {
        return DropSchemaOptions;
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getSchemaDescriptionOptions() {
        return SchemaDescriptionOptions;
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getSequenceDescriptionOptions() {
        return SequenceDescriptionOptions;
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getRebuildIndexOptions() {
        return hash();
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getComputeStatisticsOptions() {
        return ComputeStatisticsOptions;
    }

    #! override in subclasses to return driver-specific options
    private hash<auto> getReclaimSpaceOptions() {
        return ReclaimSpaceOptions;
    }

    #! returns @ref True "True" if the driver supports temporary tables; reimplement in temp-table-capable drivers
    /** the default implementation returns @ref False "False"

        @since %SqlUtil 3.1
    */
    private bool supportsTempTablesImpl() {
        return False;
    }

    #! returns the physical (driver-specific) name for a temporary table; reimplement for driver-specific mangling
    /** the default implementation returns the logical name unchanged; drivers that require a special naming
        convention for temporary tables (e.g. SQL Server \c "#" prefix, Oracle private-temporary-table
        \c "ORA$PTT_" prefix) reimplement this to return the physical name

        @param name the logical temporary-table name
        @param precreated @ref True "True" if the temporary table is pre-created / schema-managed

        @since %SqlUtil 3.1
    */
    private string getTempTableNameImpl(string name, bool precreated) {
        return name;
    }

    #! adjusts the column description for a temporary table before creation; reimplement for driver-specific limits
    /** the default implementation returns the column description unchanged; drivers reimplement this to work around
        temporary-table column limitations (e.g. Oracle private temporary tables do not support \c NOT \c NULL
        column constraints, so the Oracle driver strips them for runtime temporary tables)

        @param columns the @ref column_desc_hash "column description hash" for the temporary table
        @param precreated @ref True "True" if the temporary table is pre-created / schema-managed

        @return the (possibly adjusted) column description hash

        @since %SqlUtil 3.1
    */
    private hash<auto> prepareTempTableColumnsImpl(hash<auto> columns, bool precreated) {
        return columns;
    }

    #! tries to execute a command so that if an error occurs the current transaction status is not lost
    private auto tryExecArgsImpl(string sql, *softlist<auto> args) {
        return ds.vexec(sql, args);
    }

    #! tries to execute a command so that if an error occurs the current transaction status is not lost
    private auto tryExecRawImpl(string sql) {
        return ds.execRaw(sql);
    }

    #! returns the physical size of the given schema; reimplement in drivers with equivalent catalog metadata
    /** the default implementation returns \c -1

        @param schema the database schema to measure

        @since %SqlUtil 3.2.0
    */
    private int getSchemaPhysicalSizeImpl(string schema) {
        return GET_PHYSICAL_DB_SIZE_NOVAL;
    }

    #! returns the physical size of the current schema; reimplement in drivers that can determine it
    /** the default implementation returns \c -1

        @see @ref getCurrentSchemaPhysicalSize()

        @since %SqlUtil 3.11.0
    */
    private int getCurrentSchemaPhysicalSizeImpl() {
        return GET_PHYSICAL_DB_SIZE_NOVAL;
    }

    private abstract string getCreateSqlImpl(list l);
    private abstract list<auto> getAlignSqlImpl(hash schema_hash, *hash<auto> opt);
    private abstract list<auto> getDropSchemaSqlImpl(hash schema_hash, *hash<auto> opt);

    private abstract *AbstractSequence getSequenceImpl(string name);
    private abstract *AbstractFunction getFunctionImpl(string name);
    private abstract *AbstractFunction getProcedureImpl(string name);
    private abstract *AbstractView getViewImpl(string name);

    private abstract AbstractSequence makeSequenceImpl(string name, number start = 1, number increment = 1,
            *softnumber end, *hash<auto> opts);
    private abstract AbstractFunction makeFunctionImpl(string name, string src, *hash<auto> opts);
    private abstract AbstractFunction makeProcedureImpl(string name, string src, *hash<auto> opts);

    private abstract list<string> featuresImpl();
    private abstract list<string> listTablesImpl();
    private abstract list<string> listFunctionsImpl();
    private abstract list<string> listProceduresImpl();
    private abstract list<string> listSequencesImpl();
    private abstract list<string> listViewsImpl();

    #! returns a list of tablespace names or @ref nothing if tablespaces are not applicable to this database
    /** This base implementation returns @ref nothing; drivers that support tablespaces (or an equivalent such as
        SQL Server filegroups) override it.

        @since SqlUtil 3.12.0
    */
    private *list<string> listTablespacesImpl() {
        return NOTHING;
    }

    #! returns @ref True if the named tablespace exists, @ref False if not, or @ref nothing if not applicable
    /** This base implementation returns @ref nothing; drivers that support tablespaces (or an equivalent such as
        SQL Server filegroups) override it.

        @since SqlUtil 3.12.0
    */
    private *bool tablespaceExistsImpl(string name) {
        return NOTHING;
    }

    #! returns the next value in the given sequence
    private abstract int getNextSequenceValueImpl(string name);
    #! returns the last value issued for the given sequence in the current session
    private abstract int getCurrentSequenceValueImpl(string name);

    #! returns @ref True "True" if the database supports sequences
    private abstract bool supportsSequencesImpl();
    private abstract bool supportsPackagesImpl();
    private abstract bool supportsTypesImpl();

    #! returns @ref True "True" if the database supports materialized views; this base implementation returns @ref False "False"
    /** @since SqlUtil 3.11.0
    */
    private bool supportsMaterializedViewsImpl() {
        return False;
    }

    #! returns the set of schema export section names supported by this database driver
    /** The base implementation returns \c {"tables": True, "sequences": True, "views": True}.
        Driver subclasses override this method to declare every section they can export.
    */
    private hash<string, bool> getExportSectionsImpl() {
        return {
            "tables": True,
            "sequences": True,
            "views": True,
        };
    }

    #! refreshes a materialized view; called by refreshMaterializedView() after validation
    /** This base implementation throws an exception; databases that support materialized views override it

        @throw MATERIALIZED-VIEW-ERROR the database does not support refreshing materialized views

        @since SqlUtil 3.11.0
    */
    private refreshMaterializedViewImpl(string name, *hash<auto> opts) {
        throw "MATERIALIZED-VIEW-ERROR", sprintf("%s: database driver %y does not support refreshing materialized "
            "views", getDatasourceDesc(), ds.getDriverName());
    }

    private abstract bool rebuildIndexImpl(string name, *hash<auto> options);
    private abstract computeStatisticsImpl(*hash<auto> options);
    private abstract reclaimSpaceImpl(*hash<auto> options);
    private abstract int getPhysicalSizeImpl();
}

#! a scope helper that drops a temporary table when the object goes out of scope
/** @par Example:
    @code{.py}
dsp.beginTransaction();
on_error dsp.rollback();
on_success dsp.commit();

AbstractTable tmp = db.createTempTable("tmp_ids", cols);
TempTableHelper th(tmp);
# ... use tmp ...
# the temporary table is dropped when "th" goes out of scope (best-effort)
    @endcode

    The drop performed by the destructor is best-effort and exception-safe: any error raised while dropping the
    temporary table is swallowed (the underlying transaction may already be invalid, for example after a database
    failover, or the table may already have been dropped automatically at transaction commit with
    @ref SqlUtil::TT_Transaction scope).  Pre-created (schema-managed) temporary tables are never dropped.

    @since %SqlUtil 3.1
*/
public class TempTableHelper {
    private {
        #! the temporary table to drop on scope exit, or @ref nothing "NOTHING" once dropped/released
        *AbstractTable table;
        #! an optional log closure called with a single string argument if a drop error occurs
        *code logc;
    }

    #! creates the helper for the given temporary table
    /** @param temp_table the temporary table to drop when this object goes out of scope
        @param log an optional log closure/call reference taking a single string argument, called with a
        descriptive message if an error occurs while dropping the temporary table
    */
    constructor(AbstractTable temp_table, *code log) {
        table = temp_table;
        logc = log;
    }

    #! drops the temporary table if it has not already been dropped or released
    /** the drop is best-effort and exception-safe; see the class description
    */
    destructor() {
        dropTempTable();
    }

    #! returns the temporary table managed by this helper
    /** @return the temporary table, or @ref nothing "NOTHING" if it has already been dropped or released
    */
    *AbstractTable get() {
        return table;
    }

    #! releases the temporary table from this helper without dropping it
    /** after this call the destructor will not drop the table

        @return the released temporary table, or @ref nothing "NOTHING" if none
    */
    *AbstractTable release() {
        *AbstractTable rv = table;
        remove table;
        return rv;
    }

    #! drops the temporary table now (best-effort, exception-safe)
    dropTempTable() {
        if (!table) {
            return;
        }
        # never drop a pre-created (schema-managed) temporary table
        if (!table.isPreCreatedTempTable()) {
            try {
                table.drop();
            } catch (hash<ExceptionInfo> ex) {
                if (logc) {
                    logc(sprintf("error dropping temporary table %y: %s: %s", table.getName(), ex.err, ex.desc));
                }
            }
        }
        remove table;
    }
}
}
