# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DataSchema class definition

/** DataSchema.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace Schema {

#! Access level constants for controlling migration action permissions
/** @since Schema 1.5
*/
public const AL_UNTRUSTED = "untrusted";
public const AL_TRUSTED = "trusted";
public const AL_ADMIN = "admin";

#! A data-driven schema class that loads schema definitions from .ysm/.jsm files
/** This class extends AbstractVersionedSchema to support pure data schema definitions
    loaded from YAML (.ysm) or JSON (.jsm) files.

    It handles:
    - Loading and normalizing schema definitions
    - Auto-trigger expansion for the connected database driver
    - DPQL expression evaluation in reference data
    - Version-based migration execution with access level enforcement

    @par Example usage
    @code{.py}
    Datasource ds("pgsql:user/pass@host/db");
    DataSchema schema(ds, "my_schema.ysm");
    schema.align(True, 1);
    @endcode

    @since Schema 1.5
*/
public class DataSchema inherits AbstractVersionedSchema {
    private {
        #! The normalized schema data (auto! prevents type narrowing on mixed-type values)
        hash<auto!> schema_data;

        #! The access level for migration actions
        string access_level;

        #! Expanded tables (with auto_triggers resolved for the driver)
        *hash<auto> expanded_tables;

        #! Columns with \c populate expressions that need backfill after DDL alignment.
        #! Keyed by table name → column name → <tt>{populate: &lt;expr&gt;, notnull: bool}</tt>.
        #! Populated by \c extractPopulateColumns() in \c getTablesImpl(); consumed by
        #! \c executePopulateBackfill() in \c doPostAlignment().
        *hash<string, hash<string, hash<auto>>> pending_populates;

        #! Stored verbose level for use in checkUpgrade (set by alignIntern)
        int align_verbose = 0;

        #! True if the alignment writes the version row, which the schema's reference data does not give (qore#9426)
        bool write_version_row;

        #! Generated bookkeeping can hold rows for several independent schemas
        bool generated_version_table;
    }

    #! Creates the schema from a file path
    /** @param ds the datasource connection
        @param file_path the path to the .ysm or .jsm file
        @param opts schema options (data_ts, index_ts, db_opts)
        @param al the access level (see @ref schema_upgrade_access)

        @throw SCHEMA-ACCESS-ERROR the access level is unknown, or the effective access level is
        @ref Schema::AL_UNTRUSTED "AL_UNTRUSTED" (either explicitly or because the caller is restricted by
        @ref Schema::SchemaAccessCheck::RestrictedCallerDomains "RestrictedCallerDomains") and a key of the schema
        gives SQL text (see @ref schema_upgrade_access)
    */
    constructor(Qore::SQL::AbstractDatasource ds, string file_path,
            *hash<SchemaOptionInfo> opts, string al = AL_TRUSTED) {
        access_level = SchemaAccessCheck::checkAccessLevel(al);
        schema_data = DataSchemaLoader::loadFile(file_path);
        checkAccess();
        initDataSchema(ds, opts);
    }

    #! Creates the schema from a pre-loaded hash
    /** @param ds the datasource connection
        @param data the pre-loaded and normalized schema data hash
        @param opts schema options
        @param al the access level (see @ref schema_upgrade_access)

        @throw SCHEMA-ACCESS-ERROR the access level is unknown, or the effective access level is
        @ref Schema::AL_UNTRUSTED "AL_UNTRUSTED" (either explicitly or because the caller is restricted by
        @ref Schema::SchemaAccessCheck::RestrictedCallerDomains "RestrictedCallerDomains") and a key of the schema
        gives SQL text (see @ref schema_upgrade_access)
    */
    constructor(Qore::SQL::AbstractDatasource ds, hash<auto> data,
            *hash<SchemaOptionInfo> opts, string al = AL_TRUSTED) {
        access_level = SchemaAccessCheck::checkAccessLevel(al);
        schema_data = data;
        checkAccess();
        initDataSchema(ds, opts);
    }

    #! Returns the SQL source of the schema, if any (qore#9135)
    /** The schema is checked as a schema at the untrusted access level (see @ref schema_upgrade_access); the sections
        and tables that a subclass gives in place of the schema data are checked as SqlUtil descriptions
    */
    final private *string getDataSchemaSqlTextImpl() {
        try {
            SchemaAccessCheck::checkUntrustedDescription(schema_data);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SCHEMA-ACCESS-ERROR") {
                rethrow;
            }
            return ex.desc;
        }
        hash<auto> rest = schema - ("tables", "table_map");
        # the tables of a subclass that does not give the expanded tables of the schema data
        if (schema.tables != expanded_tables) {
            rest.tables = schema.tables;
        }
        return SqlUtil::sqlutil_description_sql_text(rest, True);
    }

    #! Refuses a schema at the untrusted access level (or from a parse-option-restricted caller) that gives SQL text, before it does anything (qore#6578, qore#9216)
    private checkAccess() {
        if (SchemaAccessCheck::effectiveAccessLevel(access_level) == AL_UNTRUSTED) {
            SchemaAccessCheck::checkUntrustedDescription(schema_data);
        }
    }

    #! Initializes the schema after schema_data is set
    /** Calls the parent init() and then sets versioned schema fields.
        This avoids the issue where the parent constructor calls virtual
        methods before schema_data is available.

        @since Schema 1.1
    */
    private initDataSchema(Qore::SQL::AbstractDatasource ds, *hash<SchemaOptionInfo> opts) {
        addVersionRecord(ds);
        init(ds, opts);
        # Set versioned schema fields (normally done in AbstractVersionedSchema constructor)
        version_table = getVersionTable();
        version_column = getVersionColumn();
        version_where = getVersionWhere();
    }

    #! Adds the version table when the schema does not define it, and checks the version row (qore#9426)
    /** The version of the schema is stored in the row of the version table that the version where clause selects
        (see @ref schema_data_version); without it, the schema has no version in the database, and an upgrade
        cannot tell which migrations to run.  A version table that the schema does not define is added with a
        primary key of the columns of the version where clause (integer columns for integer values, strings
        otherwise); it is shared with the other schemas whose version rows it holds (see getSharedTablesImpl()).
        When no reference data section of the schema gives the version row, the alignment writes it after migrations
        and reference data (see finishAlignment()).

        It runs from the constructor, before a subclass constructor: the version table is added to
        \c schema_data.tables, so a subclass that reimplements getTablesImpl() without returning the tables of the
        schema data is not supported when the version table is added.

        @param ds the datasource of the schema, whose driver selects the driver-specific options of the columns of a
        version table that the schema defines

        @throw SCHEMA-VERSION-ERROR the schema does not give the version row and the version where clause is empty or
        has a value that is not a string or an integer, which cannot be written as a row; the strict reference
        data of the version table does not have the version row, which it would delete; the reference data that
        gives the version row has other columns than the version row's, and the schema does not define the table; or
        the alignment writes the version row into a version table that the schema defines without a column of the
        version where clause or the version column, or with another column that is \c NOT \c NULL and has no default
        value (see checkVersionTableDefinition())
    */
    private addVersionRecord(Qore::SQL::AbstractDatasource ds) {
        string vt = getVersionTableImpl();
        string vc = getVersionColumnImpl();
        hash<auto> vw = getVersionWhereImpl();

        if (vw.hasKey(vc)) {
            throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the version where clause cannot include the version "
                "column %y", schema_data.schema.name, vc);
        }

        # Check every synchronized owner row, even if another section also supplies one.
        bool supplied = False;
        foreach string section in (("strict", "normal", "create_only", "insert_only")) {
            *list<auto> data = schema_data.reference_data{section}{vt};
            bool seed = section == "create_only" || section == "insert_only";
            if (data && hasVersionRow(data, vw, vc, seed)) {
                if (supplied) {
                    continue;
                }
                supplied = True;
                if (!schema_data.tables{vt}) {
                    # the table can be added only with the columns that the version row needs
                    foreach string col in (data[0]) {
                        if (!vw.hasKey(col) && col != vc) {
                            throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the %s reference data of the version "
                                "table %y has the column %y, but the schema does not define the table",
                                schema_data.schema.name, section, vt, col);
                        }
                    }
                    addVersionTable(vt, vc, vw);
                }
                # These sections only seed the row. They cannot advance it on subsequent upgrades.
                write_version_row = seed;
                if (write_version_row || generated_version_table) {
                    validateVersionKey(vw);
                }
            }
        }
        if (supplied) {
            return;
        }
        if (schema_data.reference_data.strict{vt}) {
            throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the strict reference data of the version table %y does "
                "not have the version row, which it would delete", schema_data.schema.name, vt);
        }

        validateVersionKey(vw);
        write_version_row = True;

        if (!schema_data.tables{vt}) {
            addVersionTable(vt, vc, vw);
        } else {
            checkVersionTableDefinition(ds, vt, vc, vw);
        }
    }

    #! Checks that the alignment can write the version row into the version table that the schema defines (qore#9426)
    /** The table must have each column of the version where clause and the version column, and every other column
        that is \c NOT \c NULL must get a value without one in the row: a \c default_value, an identity column
        (\c identity), or a column that the table's \c auto_triggers fill (\c created, \c modified or a column of
        \c sequence_columns).  The driver-specific options of the database's driver are applied to the columns as the
        alignment applies them.  The check runs when the schema is created, so that a version row that cannot be
        written is refused before the alignment changes the database.

        @throw SCHEMA-VERSION-ERROR the table has no column of the version where clause or no version column, or
        another column is \c NOT \c NULL without a default value
    */
    private checkVersionTableDefinition(Qore::SQL::AbstractDatasource ds, string vt, string vc, hash<auto> vw) {
        hash<auto> table = schema_data.tables{vt};
        list<string> drv = SqlUtil::AbstractSqlUtilBase::getDatasourceDriverOptionKeys(ds);

        # the columns of the table with the options of the driver, as SqlUtil applies them
        hash<auto> columns = {} + table.columns;
        if (columns.driver.typeCode() == NT_HASH) {
            *hash<auto> h = remove columns.driver{SqlUtil::SqlUtilDrivers + drv};
            foreach string key in (drv) {
                if (h{key}.typeCode() == NT_HASH) {
                    columns += h{key};
                }
            }
            if (!columns.driver) {
                remove columns.driver;
            }
        }
        foreach string name in (keys columns) {
            if (columns{name}.typeCode() != NT_HASH) {
                continue;
            }
            hash<auto> col = {} + columns{name};
            foreach string key in (drv) {
                if (col.driver{key}.typeCode() == NT_HASH) {
                    col += col.driver{key};
                }
            }
            remove col.driver;
            columns{name} = col;
        }

        foreach string col in ((keys vw) + vc) {
            if (columns{col}.typeCode() != NT_HASH) {
                throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the version table %y that the schema defines has no "
                    "column %y, which the version row needs", schema_data.schema.name, vt, col);
            }
        }

        # the columns that the auto triggers of the table fill
        hash<string, bool> filled;
        if (table.auto_triggers.created.toBool()) {
            filled.created = True;
        }
        if (table.auto_triggers.modified.toBool()) {
            filled.modified = True;
        }
        map filled{$1} = True, keys table.auto_triggers.sequence_columns;

        foreach hash<auto> i in (columns.pairIterator()) {
            if (i.value.typeCode() != NT_HASH || vw.hasKey(i.key) || i.key == vc || filled{i.key}) {
                continue;
            }
            if (i.value.notnull.toBool() && !exists i.value.default_value && !i.value.identity.toBool()) {
                throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the column %y of the version table %y that the "
                    "schema defines is NOT NULL and has no default value, so the alignment cannot write the version "
                    "row; give the column a default value, make it nullable, or give the version row in strict or "
                    "normal reference data", schema_data.schema.name, i.key, vt);
            }
        }
    }

    #! Require an owner key for generated tables and automatic version writes
    private validateVersionKey(hash<auto> vw) {
        # the row of the schema cannot be told from the rows of other schemas without a where clause
        if (!vw) {
            throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the version where clause is empty",
                schema_data.schema.name);
        }
        foreach hash<auto> i in (vw.pairIterator()) {
            if (i.value.typeCode() != NT_STRING && i.value.typeCode() != NT_INT) {
                throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the version where clause has the value %y for "
                    "column %y; the version row can only be written with string or integer values",
                    schema_data.schema.name, i.value, i.key);
            }
        }
    }

    #! Adds the version table to the schema: a primary key of the where clause's columns and the version column
    /** The added table is shared with the other schemas whose version rows it holds: an alignment creates it when it
        does not exist and never aligns it when it exists, but checks it (see getSharedTablesImpl() and
        checkSharedTableImpl()).  Its primary key is named <tt>pk_</tt><em>table</em>, shortened to 30 characters
        with a hash of the table name for a long name (see getVersionKeyName()).
    */
    private addVersionTable(string vt, string vc, hash<auto> vw) {
        generated_version_table = True;
        hash<auto> columns = map {$1.key: $1.value.typeCode() == NT_INT
            ? {"qore_type": "integer", "notnull": True}
            : {"qore_type": "string", "size": 240, "notnull": True}}, vw.pairIterator();
        columns{vc} = {"qore_type": "string", "size": 80, "notnull": True};
        schema_data.tables{vt} = {
            "columns": columns,
            "primary_key": {"name": DataSchema::getVersionKeyName(vt), "columns": keys vw},
        };
    }

    #! Returns the name of the primary key of an added version table: within 30 characters, the same for every schema
    private static string getVersionKeyName(string vt) {
        # the identifier limit of Oracle before 12.2
        int max_len = 30;
        string name = "pk_" + vt;
        if (name.length() <= max_len) {
            return name;
        }
        # the prefix of the name and a hash of the full name, so that names with the same prefix differ
        string suffix = "_" + SHA256(vt).substr(0, 8);
        return name.substr(0, max_len - suffix.length()) + suffix;
    }

    #! Returns the version table if it was added to the schema, as it is shared with other schemas (qore#9426)
    /** @return the name of the added version table, or @ref nothing if the schema defines its version table

        @since Schema 1.13.0
    */
    private *hash<string, bool> getSharedTablesImpl() {
        if (generated_version_table) {
            return {version_table: True};
        }
    }

    #! Checks that the version table in the database, which the schema shares with other schemas, can hold its row
    /** The alignment does not align the version table that was added to the schema when it exists in the database,
        as it would drop what the other schemas need in it (qore#9426).  The table must have each column of the
        version where clause and the version column, and every other \c NOT \c NULL column must have a default value
        (or be an identity column); the reference data of the schema for the table must give only columns of the
        table, and the table must have a primary key, unique constraint or unique index of columns of the reference
        data, which updates the rows.  It is called before the alignment runs any SQL.

        @param name the name of the shared table
        @param t the table in the database

        @throw SCHEMA-VERSION-ERROR the table in the database cannot hold the version row of the schema; the error
        names the table and the column; define the version table in the schema, or choose another version table

        @since Schema 1.13.0
    */
    private checkSharedTableImpl(string name, AbstractTable t) {
        if (!generated_version_table || name != version_table) {
            return;
        }
        string vc = getVersionColumnImpl();
        hash<auto> vw = getVersionWhereImpl();
        string advice = "define the version table in the schema, or choose another version_table";

        # the columns of the table in the database, by their names in lower case
        hash<string, AbstractColumn> cols = map {$1.name.lwr(): $1}, t.describe().iterator();
        foreach string col in ((keys vw) + vc) {
            if (!cols{col.lwr()}) {
                throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the version table %y in the database, which the "
                    "schema shares with other schemas, has no column %y, which the version row needs; %s",
                    schema_data.schema.name, name, col, advice);
            }
        }
        hash<string, bool> row_cols = map {$1.lwr(): True}, (keys vw) + vc;
        foreach AbstractColumn c in (hash_values(cols)) {
            if (row_cols{c.name.lwr()}) {
                continue;
            }
            if (!c.nullable && !exists c.def_val && !c.identity_driver) {
                throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the column %y of the version table %y in the "
                    "database, which the schema shares with other schemas, is NOT NULL and has no default value, so "
                    "the version row cannot be written; %s", schema_data.schema.name, c.name, name, advice);
            }
        }

        # the reference data of the schema for the table is upserted into it (strict reference data of an added
        # version table is upserted as normal reference data)
        foreach string section in (("strict", "normal", "insert_only", "create_only")) {
            *list<auto> data = schema_data.reference_data{section}{name};
            if (!data) {
                continue;
            }
            hash<string, bool> data_cols = map {$1.lwr(): True}, data[0];
            foreach string col in (data[0]) {
                if (!cols{col.lwr()}) {
                    throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the version table %y in the database, which "
                        "the schema shares with other schemas, has no column %y of the %s reference data of the "
                        "schema; %s", schema_data.schema.name, name, col, section, advice);
                }
            }
            if (!DataSchema::hasUniqueKey(t, data_cols)) {
                throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the version table %y in the database, which the "
                    "schema shares with other schemas, has no primary key, unique constraint or unique index of the "
                    "columns of the %s reference data of the schema (%y), which its rows are written with; %s",
                    schema_data.schema.name, name, section, data[0], advice);
            }
        }
    }

    #! Returns True if the table has a primary key, unique constraint or unique index of the given columns only
    /** As the upsert of reference data needs it
    */
    private static bool hasUniqueKey(AbstractTable t, hash<string, bool> cols) {
        code covered = bool sub (Columns key_cols) {
            if (key_cols.empty()) {
                return False;
            }
            foreach string col in (key_cols.keys()) {
                if (!cols{col.lwr()}) {
                    return False;
                }
            }
            return True;
        };
        if (covered(t.getPrimaryKey())) {
            return True;
        }
        foreach AbstractConstraint c in (t.getConstraints().iterator()) {
            if (c instanceof AbstractUniqueConstraint && covered(cast<AbstractUniqueConstraint>(c))) {
                return True;
            }
        }
        foreach AbstractIndex ix in (t.getIndexes().iterator()) {
            if (ix.unique && covered(ix.columns)) {
                return True;
            }
        }
        return False;
    }

    #! Writes the version row when the schema's reference data does not give it (qore#9426)
    /** The row that the version where clause selects is updated, or inserted if there is none; the version table
        needs no primary key for it
    */
    private writeVersionRow(int verbose) {
        AbstractTable t = (new Table(getDatasource(), version_table)).getTable();
        hash<auto> set = {version_column: getVersion()};
        if (!t.update(set, version_where)) {
            t.insert(version_where + set);
        }
        if (verbose > 0) {
            logpf("version %s recorded in %s.%s", getVersion(), version_table, version_column);
        }
    }

    #! Returns True if the reference data of the version table has the row that the version where clause selects
    private bool hasVersionRow(list<auto> data, hash<auto> vw, string vc, bool seed) {
        bool found = False;
        list<auto> header = data[0];
        hash<string, int> pos;
        for (int i = 0; i < header.size(); ++i) {
            pos{header[i]} = i;
        }
        foreach string col in (keys vw) {
            if (!pos.hasKey(col)) {
                return False;
            }
        }
        for (int i = 1; i < data.size(); ++i) {
            bool match = True;
            foreach hash<auto> w in (vw.pairIterator()) {
                # A NULL reference key cannot identify an owner with a zero or empty key (#9802).
                auto key = data[i][pos{w.key}];
                if ((key === NULL) != (w.value === NULL) || key != w.value) {
                    match = False;
                    break;
                }
            }
            if (match) {
                if (!seed && (!pos.hasKey(vc) || data[i][pos{vc}] !== getVersionImpl())) {
                    throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: the version row must specify the target version "
                        "%y in column %y", schema_data.schema.name, getVersionImpl(), vc);
                }
                found = True;
            }
        }
        return found;
    }

    #! A shared table alone tells us nothing about this owner
    private bool hasInstalledTable(string table_name) {
        if (generated_version_table && table_name == version_table) {
            return exists getSchemaVersion();
        }
        return AbstractSchema::hasInstalledTable(table_name);
    }

    #! Drop only this owner's objects and keep the generated table, even on a forced drop
    hash getDropDefinition() {
        hash def = schema;
        if (generated_version_table) {
            remove def.tables{version_table};
        }
        return def;
    }

    private finishDrop() {
        if (generated_version_table) {
            Table t(getDatasource(), version_table);
            if (t.checkExistence()) {
                t.del(version_where);
            }
        }
    }

    #! Returns the schema name
    private string getNameImpl() {
        return schema_data.schema.name;
    }

    #! Returns the schema version
    private string getVersionImpl() {
        return schema_data.schema.version;
    }

    #! Returns the version table name
    private string getVersionTableImpl() {
        return schema_data.schema.version_table ?? "schema_version";
    }

    #! Returns the version column name
    private string getVersionColumnImpl() {
        return schema_data.schema.version_column ?? "version";
    }

    #! Returns the where clause hash for the version row
    private hash getVersionWhereImpl() {
        return schema_data.schema.version_where ?? {"name": schema_data.schema.name};
    }

    #! Returns the table definitions with auto_triggers expanded for the current driver
    /** Also extracts \c populate metadata from column definitions: for columns with
        \c populate + \c notnull that are new in a table already in the DB, the \c notnull
        flag is temporarily stripped so DDL alignment adds them as nullable. The \c populate
        expressions are stored in \c pending_populates for \c executePopulateBackfill().  A table that is not in the
        DB yet has no rows to populate, so its columns are created as they are declared.
    */
    private *hash<auto> getTablesImpl() {
        if (!schema_data.tables) {
            return NOTHING;
        }

        if (!expanded_tables) {
            # the triggers of the database's native driver, also through a generic driver (ex: jdbc)
            string driver = SqlUtil::AbstractSqlUtilBase::getDatasourceDriverOptionKeys(getDatasource())[0];
            expanded_tables = DataSchemaLoader::expandAutoTriggers(schema_data.tables, driver);
            # extract populate metadata and prepare columns for safe DDL addition
            pending_populates = extractPopulateColumns(\expanded_tables);
        }

        return expanded_tables;
    }

    #! Returns sequence definitions
    private *hash<auto> getSequencesImpl() {
        return schema_data.sequences;
    }

    #! Returns type definitions
    private *hash<auto> getTypesImpl() {
        return schema_data.types;
    }

    #! Returns function definitions
    private *hash<auto> getFunctionsImpl() {
        return schema_data.functions;
    }

    #! Returns procedure definitions
    private *hash<auto> getProceduresImpl() {
        return schema_data.procedures;
    }

    #! Returns package definitions
    private *hash<auto> getPackagesImpl() {
        return schema_data.packages;
    }

    #! Returns materialized view definitions
    private *hash<auto> getMaterializedViewsImpl() {
        return schema_data.materialized_views;
    }

    #! Returns index options
    private *hash<auto> getIndexOptionsImpl() {
        return schema_data.index_options;
    }

    #! Returns column options
    private *hash<auto> getColumnOptionsImpl() {
        return schema_data.column_options;
    }

    #! Returns strict reference data with DPQL expressions evaluated
    private *hash<auto> getStrictReferenceDataHashImpl() {
        *hash<auto> data = schema_data.reference_data.strict;
        if (generated_version_table && data{version_table}) {
            # A strict synchronization would delete other owners. Upsert this entry with normal data.
            remove data{version_table};
        }
        return evalReferenceData(data);
    }

    #! Returns normal reference data with DPQL expressions evaluated
    private *hash<auto> getReferenceDataHashImpl() {
        *hash<auto> data = schema_data.reference_data.normal;
        if (generated_version_table && schema_data.reference_data.strict{version_table}) {
            data{version_table} = schema_data.reference_data.strict{version_table};
        }
        return evalReferenceData(data);
    }

    #! Returns create-only reference data with DPQL expressions evaluated
    private *hash<auto> getCreateOnlyReferenceDataImpl() {
        return evalReferenceData(schema_data.reference_data.create_only);
    }

    #! Returns insert-only reference data with DPQL expressions evaluated
    private *hash<auto> getInsertOnlyReferenceDataImpl() {
        return evalReferenceData(schema_data.reference_data.insert_only);
    }

    #! Returns the access level
    string getAccessLevel() {
        return access_level;
    }

    #! Returns the loaded schema data hash
    hash<auto> getSchemaData() {
        return schema_data;
    }

    #! Returns the list of migrations defined in the schema
    *list<auto> getMigrations() {
        return schema_data.migrations;
    }

    #! Returns the migrations that an alignment would run now, given the version stored in the database
    /** Reads the schema version currently stored in the database and returns the migration definitions that an
        upgrade from that version to the schema's target version would run, in declaration order, applying the same
        version and source-version gating as the alignment
        (@ref Schema::MigrationExecutor::migrationApplies() "MigrationExecutor::migrationApplies()").  Used by
        \c qschema \c diff to preview the migrations of an upgrade (qore#9427).

        @return the applicable migration definition hashes; an empty list if the schema does not exist in the
        database (a first-time install runs no migration), if no version string is stored, if the schema is already
        at or above its target version, or if the schema defines no applicable migration

        @since Schema 1.20.0
    */
    list<hash<auto>> getPendingMigrations() {
        *softstring current = getSchemaVersion();
        if (!current.val() || !schema_data.migrations) {
            return ();
        }
        string current_version = current ?? "";
        string target = getVersion();
        return cast<list<hash<auto>>>((
            map $1, schema_data.migrations, MigrationExecutor::migrationApplies($1, current_version, target)
        ));
    }

    #! Overrides alignIntern to capture verbose level for use in checkUpgrade
    private SchemaCallbackHelper alignIntern(bool force = False, int verbose = 0, bool do_msgs = True,
            bool manage_transaction = True) {
        # Check the complete migration plan before any alignment or migration
        # runs. These actions can commit the datasource independently, so they
        # cannot participate in a caller-owned rollback-only preview.
        if (!manage_transaction) {
            foreach hash<auto> migration in (schema_data.migrations ?? ()) {
                foreach string phase in (("pre_align", "post_align")) {
                    foreach hash<auto> step in (migration{phase} ?? ()) {
                        if (inlist(step.action, ("sql", "script", "reconcile_table"))) {
                            throw "SCHEMA-TRANSACTION-ERROR", sprintf(
                                "migration action %y requires managed transactions", step.action);
                        }
                    }
                }
            }
        }
        align_verbose = verbose;
        return AbstractSchema::alignIntern(force, verbose, do_msgs, manage_transaction);
    }

    #! Checks whether the schema can be updated, and adds the indexes that its table reconciliations created
    /** Runs the pre-alignment migration steps of an upgrade (@ref checkUpgrade()); a schema that can be updated then
        gets the indexes that its \c reconcile_table migrations created in the database added to the descriptions of
        its tables (@ref addReconciledIndexes()), so that the alignment keeps them

        @param force align even when the stored version matches
        @param initial_schema_info the schema info hash, with the current version of the database, if known

        @return True if the schema can be updated

        @since Schema 1.9
    */
    private bool checkUpdateSchema(bool force, reference<hash<auto>> initial_schema_info) {
        # Existing objects with no stored version give no safe starting point for migration.
        if (schema_data.migrations && !getSchemaVersion()) {
            throw "SCHEMA-VERSION-ERROR", sprintf("schema %y: unknown migration baseline, restore the verified "
                "version row before upgrading", getName());
        }
        bool rv = AbstractVersionedSchema::checkUpdateSchema(force, \initial_schema_info);
        if (rv) {
            addReconciledIndexes();
        }
        return rv;
    }

    #! Adds the indexes that the table reconciliations of the schema created to the descriptions of their tables
    /** A \c reconcile_table migration creates the reviewed indexes of its contract and, for a table that keeps a
        primary key on other columns than the canonical key, a unique index on the canonical key named
        <em>primary-key-name</em><tt>_schema_unique</tt>.  An alignment drops an index that the description of its
        table does not have, so each such index that a table of the schema has in the database with the reviewed
        definition is added to the description of the table, unless the description declares an index with its name
        or with its definition under another name, has no column of the index, or, for the unique index on the
        canonical key, has its primary key on the canonical key, which takes the index as its own.

        An index of a migration that has not run yet, as a \c post_align migration of the upgrade that is being
        aligned, or of a first installation, which runs no migration, is not in the database, and is not added: the
        alignment does not create it before its migration.

        @throw DATA-SCHEMA-TABLE-MIGRATION-ARG-ERROR the contract of a \c reconcile_table migration is invalid

        @since Schema 1.9
    */
    private addReconciledIndexes() {
        foreach hash<auto> migration in (schema_data.migrations ?? ()) {
            foreach string phase in (("pre_align", "post_align")) {
                foreach hash<auto> step in (migration{phase} ?? ()) {
                    if (step.action != "reconcile_table") {
                        continue;
                    }
                    hash<auto> contract = DataSchemaTableMigration::validate_contract(step.contract);
                    *hash<auto> desc = schema.tables{contract.table};
                    if (!desc) {
                        continue;
                    }
                    SqlUtil::AbstractTable live = (new SqlUtil::Table(getDatasource(), contract.table)).getTable();
                    if (!live.checkExistence()) {
                        continue;
                    }
                    hash<auto> live_indexes = live.getDescriptionHash().indexes ?? {};
                    string canonical_key = contract.constraints_and_indexes.primary_key.columns[0];
                    string unique_name = DataSchemaTableMigration::bounded_identifier(
                        contract.constraints_and_indexes.primary_key.name + "_schema_unique");
                    foreach hash<auto> i in (DataSchemaTableMigration::created_indexes(contract).pairIterator()) {
                        if (desc.indexes{i.key} || !live_indexes{i.key}
                            || !DataSchemaTableMigration::index_matches(live_indexes{i.key}, i.value.columns,
                                i.value.unique)) {
                            continue;
                        }
                        if ((map 1, i.value.columns, !desc.columns{$1})) {
                            continue;
                        }
                        if (i.key == unique_name && desc.primary_key.columns == (canonical_key,)) {
                            continue;
                        }
                        if ((map 1, (desc.indexes ?? {}).iterator(), $1.columns == i.value.columns
                            && ($1.unique ?? False).toBool() == i.value.unique)) {
                            continue;
                        }
                        schema.tables{contract.table}.indexes{i.key} = i.value;
                        desc.indexes{i.key} = i.value;
                    }
                }
            }
        }
    }

    #! Executes pre-alignment migration steps when upgrading
    /** Called by AbstractVersionedSchema when the database schema is older than the target.

        @param current_version the current schema version in the database
        @return True to proceed with the upgrade
    */
    private bool checkUpgrade(string current_version) {
        if (schema_data.migrations) {
            MigrationExecutor executor(getDatasource(), access_level,
                align_verbose, NOTHING, ddl_change_callback);
            executor.executeMigrations(schema_data.migrations, current_version,
                getVersion(), "pre_align");
        }
        return True;
    }

    #! Executes post-alignment migration steps
    /** Called after DDL alignment is complete, before reference data management.

        @param table_cache the table cache populated during alignment
        @param first_time_install True if this is the initial schema creation
        @param initial_schema_info schema info hash with current_version
        @param verbose the verbosity level
    */
    private doPostAlignment(SqlUtil::Tables table_cache, bool first_time_install,
            *hash<auto> initial_schema_info, int verbose) {
        # backfill new columns with populate expressions (must run before migrations so
        # migration steps can depend on the populated columns)
        if (pending_populates && !first_time_install) {
            executePopulateBackfill(table_cache, verbose);
        }

        if (schema_data.migrations && !first_time_install && initial_schema_info.current_version) {
            MigrationExecutor executor(getDatasource(), access_level,
                verbose, NOTHING, ddl_change_callback);
            executor.executeMigrations(schema_data.migrations, initial_schema_info.current_version,
                getVersion(), "post_align", table_cache, initial_schema_info);
        }
    }

    private finishAlignment(int verbose) {
        if (write_version_row) {
            writeVersionRow(verbose);
        }
    }

    #! Extracts populate metadata and strips populate/notnull from genuinely new columns
    /** For each table that has columns with a \c populate attribute, this method:
        - snapshots the current DB columns (to detect which columns are genuinely new)
        - for each populate column that is new in a table that is already in the DB: stores the populate info,
          strips \c notnull (so DDL adds it nullable) and strips \c populate (not a GenericColumnInfo key)
        - for columns that already exist, and for the columns of a table that is not in the DB yet, which has no
          rows to populate: just strips \c populate, so the column is created as it is declared

        @param tables reference to the expanded tables hash (modified in place)
        @return a hash of populate metadata (table → column → info), or NOTHING if none
    */
    private *hash<string, hash<string, hash<auto>>> extractPopulateColumns(
            reference<hash<auto>> tables) {
        Qore::SQL::AbstractDatasource ds = getDatasource();
        hash<string, hash<string, hash<auto>>> result();

        foreach hash<auto> tpair in (tables.pairIterator()) {
            string table_name = tpair.key;
            if (!tpair.value.columns) {
                continue;
            }

            # quick scan: does any column have a populate key?
            bool has_populate = False;
            foreach hash<auto> cpair in (tpair.value.columns.pairIterator()) {
                if (exists cpair.value.populate) {
                    has_populate = True;
                    break;
                }
            }
            if (!has_populate) {
                continue;
            }

            # snapshot the columns that currently exist in the DB for this table; checkExistence() reports a table
            # that is not in the DB, so an exception here is a real error
            AbstractTable at = (new SqlUtil::Table(ds, table_name)).getTable();
            bool table_exists = at.checkExistence();
            hash<string, bool> existing_cols = table_exists ? map {$1: True}, at.describe().keys() : {};

            foreach hash<auto> cpair in (tpair.value.columns.pairIterator()) {
                string col_name = cpair.key;
                if (!exists cpair.value.populate) {
                    continue;
                }

                auto populate_val = cpair.value.populate;
                # strip populate from the column def (not a GenericColumnInfo key)
                delete tables{table_name}.columns{col_name}.populate;

                if (!table_exists || existing_cols{col_name}) {
                    # the column already exists in the DB, or its table is created with it and has no rows to
                    # populate — skip populate, keep notnull as-is
                    continue;
                }

                # column is genuinely new — store populate info and temporarily strip notnull
                hash<auto!> info();
                info.populate = populate_val;
                info.notnull = tables{table_name}.columns{col_name}.notnull ?? False;

                if (!result.hasKey(table_name)) {
                    result{table_name} = {};
                }
                result{table_name}{col_name} = info;

                # strip notnull so DDL adds the column as nullable
                if (info.notnull) {
                    delete tables{table_name}.columns{col_name}.notnull;
                }
            }
        }

        return result ? result : NOTHING;
    }

    #! Executes backfill and NOT NULL re-application for columns with populate attributes
    /** For each table/column in \c pending_populates:
        1. Renders the populate expression to a SQL UPDATE
        2. Executes <tt>UPDATE ... SET col = &lt;expr&gt; WHERE col IS NULL</tt>
        3. If the column was originally NOT NULL: the column is made NOT NULL with the DDL of the database's
           SqlUtil driver (@ref SqlUtil::AbstractColumn::getModifySql() "AbstractColumn::getModifySql()"); a
           database that cannot change the column raises an exception, as SQLite before 3.53.0 does

        @param table_cache the template tables of the alignment, which declare the columns
        @param verbose the verbosity level
    */
    private executePopulateBackfill(SqlUtil::Tables table_cache, int verbose) {
        Qore::SQL::AbstractDatasource ds = getDatasource();

        foreach hash<auto> tpair in (pending_populates.pairIterator()) {
            string table_name = tpair.key;

            # get a live table object reflecting the current DB state after DDL alignment
            AbstractTable table = (new SqlUtil::Table(ds, table_name)).getTable();

            foreach hash<auto> cpair in (tpair.value.pairIterator()) {
                string col_name = cpair.key;
                hash<auto> pop_info = cpair.value;

                if (verbose > 0) {
                    info_callback(sprintf("populating %s.%s", table_name, col_name),
                        AbstractDatabase::AC_Update);
                }

                # render and execute the backfill UPDATE with the values it binds
                hash<SqlCommandInfo> update = renderPopulateUpdate(table, col_name, pop_info.populate);
                int rows = ds.vexec(update.sql, update.args);

                if (verbose > 0) {
                    info_callback(sprintf("  %d row%s populated", rows, rows == 1 ? "" : "s"),
                        AbstractDatabase::AC_Update);
                }

                # re-apply NOT NULL if it was stripped: the column becomes the column the schema declares (the
                # template that alignment added it from, with every driver-specific attribute), NOT NULL
                if (pop_info.notnull) {
                    AbstractColumn target = table_cache{table_name}.describe(){col_name}.copy();
                    target.nullable = False;
                    foreach string sql in (table.describe(){col_name}.getModifySql(table, target)) {
                        # DDL has no arguments, so no placeholder is read in it
                        ds.execRaw(sql);
                    }
                    if (verbose > 0) {
                        info_callback(sprintf("  NOT NULL constraint applied to %s.%s",
                            table_name, col_name), AbstractDatabase::AC_Update);
                    }
                }
            }
        }
    }

    #! Renders a populate expression to a complete UPDATE SQL statement
    /** Supports 4 forms:
        - \c {field: col} — field reference: \c UPDATE t SET new_col = col WHERE new_col IS NULL
        - literal scalar — <tt>UPDATE t SET col = &lt;literal&gt; WHERE col IS NULL</tt>
        - \c {exp: name, args: [...]} — DPQL expression rendered via the SqlUtil expression map
          when possible, otherwise evaluated client-side as a bind value
        - \c {sql: {driver: "..."}} — raw per-driver SQL expression embedded in the UPDATE

        @param table the live AbstractTable object for expression rendering
        @param col_name the column being populated
        @param populate_val the populate value from the schema definition
        @return a complete SQL UPDATE statement and the values it binds, ready for execution

        @throw POPULATE-ERROR the populate value has no form given above; a field is not a column; an expression has
        more than @ref DataProvider::DpqlMaxExpressionLevels levels
    */
    private hash<SqlCommandInfo> renderPopulateUpdate(AbstractTable table, string col_name, auto populate_val) {
        string tname = table.getSqlName();
        # the column name as the database requires it (a reserved word is quoted)
        string column = table.getColumnSqlName(col_name);

        # literal scalar: inline the value (SqlUtil will handle quoting via %v)
        if (populate_val.typeCode() != NT_HASH) {
            return <SqlCommandInfo>{
                "sql": sprintf("update %s set %s = %s where %s is null",
                    tname, column, table.getSqlValue(populate_val), column),
                "args": (),
            };
        }

        hash<auto> ph = populate_val;

        # {field: col} shorthand — copy from another column
        if (ph.hasKey("field")) {
            string source = DataSchema::getPopulateColumn(table, col_name,
                <DataProviderFieldReference>{"field": ph.field});
            return <SqlCommandInfo>{
                "sql": sprintf("update %s set %s = %s where %s is null",
                    tname, column, table.getColumnSqlName(source), column),
                "args": (),
            };
        }

        # {sql: {pgsql: "...", ...}} — raw per-driver SQL
        if (ph.hasKey("sql")) {
            string driver = getDatasource().getDriverName();
            *string raw_sql;
            if (ph.sql.typeCode() == NT_HASH) {
                # the SQL under the driver's own name, else under the key of the database's native driver
                raw_sql = SqlUtil::AbstractSqlUtilBase::getDriverValue(ph.sql,
                    SqlUtil::AbstractSqlUtilBase::getDatasourceDriverOptionKeys(getDatasource()));
            } else if (ph.sql.typeCode() == NT_STRING) {
                raw_sql = ph.sql;
            }
            if (!raw_sql.val()) {
                throw "POPULATE-ERROR", sprintf("table %y column %y: populate.sql has no "
                    "entry for driver %y", table.getName(), col_name, driver);
            }
            return <SqlCommandInfo>{
                "sql": sprintf("update %s set %s = %s where %s is null", tname, column, raw_sql, column),
                "args": (),
            };
        }

        # {exp: name, args: [...]} — DPQL expression
        if (ph.hasKey("exp")) {
            # the methods below call themselves for each level
            if (DpqlParser::hasTooManyLevels(ph)) {
                throw "POPULATE-ERROR", sprintf("table %y column %y: the populate expression has too many levels: at "
                    "most %d expressions can be inside each other", table.getName(), col_name,
                    DpqlMaxExpressionLevels);
            }

            # try the SqlUtil expression map first (server-side SQL rendering)
            hash<auto> exp_map = table.getExpressionMap();
            string exp_name = ph.exp;
            *hash<auto> sql_exp = exp_map{exp_name};
            if (!sql_exp) {
                # check OperatorAliasMap for alternate names
                *string alias = DataProvider::OperatorAliasMap{exp_name};
                if (alias.val()) {
                    sql_exp = exp_map{alias};
                }
            }

            # convert plain field-reference / sub-expression hashes (as parsed from .ysm/.jsm)
            # into the typed hashdecls the expression engine requires
            list<auto> exp_args = map DataSchema::normalizeDpqlArg($1), (ph.args ?? ());
            # a field reference is a field path: one key is a column, which SqlUtil names as the database requires
            exp_args = map DataSchema::getPopulateArg(table, col_name, $1), exp_args;

            if (sql_exp) {
                # expression exists in the SQL expression map — use SqlUtil to render it
                hash<auto> set_hash = {};
                set_hash{col_name} = <DataProviderExpression>{
                    "exp": exp_name,
                    "args": exp_args,
                };
                hash<auto> where_hash = {col_name: NULL};
                # the SQL binds the values of the expression, such as the 1 of "@amount + 1"
                return table.getUpdateSql(set_hash, where_hash);
            }

            # fallback: evaluate expression client-side and use as a literal
            auto result_val = AbstractDataProvider::evalGenericExpression({},
                <DataProviderExpression>{
                    "exp": exp_name,
                    "args": exp_args,
                });
            return <SqlCommandInfo>{
                "sql": sprintf("update %s set %s = %s where %s is null",
                    tname, column, table.getSqlValue(result_val), column),
                "args": (),
            };
        }

        throw "POPULATE-ERROR", sprintf("table %y column %y: unrecognized populate format; "
            "expected a literal, {field: col}, {exp: name, args: [...]}, or {sql: {driver: '...'}}; "
            "got: %y", table.getName(), col_name, ph);
    }

    #! Converts a plain DPQL argument (as parsed from .ysm/.jsm) into a typed hashdecl
    /** Field references (\c {field: ...}) and nested expressions (\c {exp: ..., args: [...]}) are
        represented as plain hashes when a schema is loaded from YAML or JSON.  The SqlUtil
        expression engine matches arguments by their concrete hashdecl type
        (@ref DataProvider::DataProviderFieldReference / @ref DataProvider::DataProviderExpression), so this converts those
        plain hashes to the typed form, recursing into nested expression arguments.  Any other value
        (literal scalar, list, or hash without an \c "exp"/"field" key) is returned unchanged.

        @param arg the plain populate argument to normalize

        @return the argument with field references and sub-expressions converted to typed hashdecls
    */
    private static auto normalizeDpqlArg(auto arg) {
        if (arg.typeCode() == NT_HASH) {
            if (arg.hasKey("exp")) {
                return <DataProviderExpression>{
                    "exp": arg.exp,
                    "args": map DataSchema::normalizeDpqlArg($1), (arg.args ?? ()),
                };
            }
            if (arg.hasKey("field")) {
                return <DataProviderFieldReference>{"field": arg.field};
            }
        }
        return arg;
    }

    #! Returns the column a field reference of a populate expression names
    /** The field of a field reference is a field path
        (@ref DataProvider::AbstractDataProvider::getFieldPath() "AbstractDataProvider::getFieldPath()"): a path of one key is the column of that name

        @param table the table
        @param col_name the column being populated
        @param ref the field reference

        @return the name of the column

        @throw POPULATE-ERROR the field is a field path of more than one key, which is not a column, or its key has a
        dot, which SqlUtil and the database read as a table and a column

        @since Schema 1.9
    */
    private static string getPopulateColumn(AbstractTable table, string col_name,
            hash<DataProviderFieldReference> ref) {
        list<string> path = ref.field_path ?? AbstractDataProvider::getFieldPath(ref.field);
        if (path.size() != 1) {
            throw "POPULATE-ERROR", sprintf("table %y column %y: the populate field \"%s\" is not a column: a field "
                "path of more than one key cannot be read from a table", table.getName(), col_name, ref.field);
        }
        if (path[0].find(".") >= 0) {
            throw "POPULATE-ERROR", sprintf("table %y column %y: the populate field \"%s\" cannot be named as a "
                "column: a column name with a dot is read as a table and a column", table.getName(), col_name,
                ref.field);
        }
        return path[0];
    }

    #! Returns an argument of a populate expression with its field references given as columns
    /** @param table the table
        @param col_name the column being populated
        @param arg the argument

        @return the argument with its field references given as columns (@ref getPopulateColumn())

        @since Schema 1.9
    */
    private static auto getPopulateArg(AbstractTable table, string col_name, auto arg) {
        code<hash<DataProviderFieldReference>(hash<DataProviderFieldReference>)> column_ref =
                hash<DataProviderFieldReference> sub (hash<DataProviderFieldReference> ref) {
            return <DataProviderFieldReference>{"field": DataSchema::getPopulateColumn(table, col_name, ref)};
        };
        if (arg instanceof hash<DataProviderFieldReference>) {
            return column_ref(arg);
        }
        if (arg instanceof hash<DataProviderExpression>) {
            return AbstractDataProvider::translateFieldReferences(cast<hash<DataProviderExpression>>(arg),
                column_ref);
        }
        return arg;
    }

    #! Evaluates DPQL expressions in reference data
    private *hash<auto> evalReferenceData(*hash<auto> ref_hash) {
        if (!ref_hash) {
            return NOTHING;
        }

        hash<auto!> result();
        foreach hash<auto> pair in (ref_hash.pairIterator()) {
            result{pair.key} = DataSchemaLoader::evalReferenceDataExpressions(pair.value);
        }
        return result;
    }
} # class DataSchema

} # namespace Schema
