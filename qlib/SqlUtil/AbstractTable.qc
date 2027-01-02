# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractTable class definition

/* AbstractTable.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! the base abstract class for the table implementation
/** Use @ref SqlUtil::Table if you need to construct table object directly
*/
public class AbstractTable inherits AbstractSqlUtilBase {
    public {
        #! table options
        /** The following keys can be set for this option:
            - \c native_case: (\c bool_type) if @ref True "True" then objects will be returned in the case the
              database server returns them in even if the database server uses case-insensitive names; normally in
              this case %SqlUtil will convert the names to lower-case
            - \c table_cache: (@ref SqlUtil::Tables "Tables") an optional table cache for maintaining cached tables
              and foreign key relationships between tables
        */
        const hash<auto> TableOptions = {
            "native_case": Type::Boolean,
            "table_cache": "Tables",
        };

        #! default index options
        /**
            - \c index_tablespace: (@ref string_type) a string giving the index tablespace to use for indexes
            - \c replace: (\c bool_type) if @ref True "True" and supported by the underlying db driver
              "create or replace" text is used when creating objects
            - \c method: (@ref string_type) the access method for the index (e.g. \c "btree", \c "hash",
              \c "gist", \c "gin", \c "brin", \c "ivfflat", \c "hnsw" on PostgreSQL; \c "btree" or \c "hash"
              on MySQL; \c "bitmap", \c "reverse", or an \c INDEXTYPE name on Oracle; \c "clustered",
              \c "nonclustered", or \c "columnstore" on MSSQL); drivers that cannot express a given method will throw
              \c INDEX-OPTION-ERROR at alignment time
            - \c with: (@ref hash_type) method-specific storage options rendered as
              \c "WITH (k1 = v1, k2 = v2, ...)" on pgsql and mssql, or as a \c PARAMETERS('...') string on
              Oracle domain indexes; throws \c INDEX-OPTION-ERROR on drivers that do not support it
            - \c opclass: (@ref hash_type) per-column operator class (PostgreSQL only), mapping column name
              to operator class name (e.g. \c {"embedding": "vector_cosine_ops"}); throws
              \c INDEX-OPTION-ERROR on drivers that do not support it
            - \c partition_aligned: (@ref bool_type) if @ref True "True", requires the index (or the
              supporting index for a primary key or unique constraint) to be physically aligned with the table's
              partitioning.  The table must be partitioned, and a unique aligned key must contain every partition
              key column.  Drivers map this portable intent to their native representation (for example an Oracle
              \c LOCAL index or a SQL Server index on the table's partition scheme); on PostgreSQL and MySQL this
              confirms the inherent partition-local behavior of indexes on partitioned tables
        */
        const hash<auto> IndexOptions = {
            "index_tablespace": Type::String,
            "replace": Type::Boolean,
            "method": Type::String,
            "with": Type::Hash,
            "opclass": Type::Hash,
            "partition_aligned": Type::Boolean,
        };

        #! default constraint options
        /** currently this option is identical to @ref SqlUtil::AbstractTable::IndexOptions
        */
        const ConstraintOptions = IndexOptions;

        #! default cache options
        const hash<string, string> CacheOptions = {
            "table_cache": "Tables",
        };

        #! default foreign constraint options
        /** The following keys can be set for this option:
            - \c table_cache: (@ref SqlUtil::Tables "Tables") an optional table cache for maintaining cached tables
              and foreign key relationships between tables
            - \c deferrable: (@ref bool_type) if @ref True "True", constraint checks can be deferred until
              transaction commit; only the PostgreSQL and Oracle drivers support deferrable foreign constraints
              (see
              @ref SqlUtil::AbstractTable::supportsDeferrableForeignConstraints() "supportsDeferrableForeignConstraints()"), which create, describe and compare them; every other
              driver (MySQL, SQL Server and Sybase, SQLite and Firebird) refuses this option with
              \c FOREIGN-CONSTRAINT-ERROR.  The SQL of a foreign constraint object gives deferrability only on
              PostgreSQL and Oracle, so a @ref SqlUtil::AbstractForeignConstraint::deferrable "deferrable" member
              set directly on a foreign constraint of another driver has no effect
            - \c initially_deferred: (@ref bool_type) if @ref True "True", constraint checks are deferred by
              default; requires \c deferrable to be @ref True "True"
        */
        const ForeignConstraintOptions = ConstraintOptions + {
            "table_cache": "Tables",
            "deferrable": Type::Boolean,
            "initially_deferred": Type::Boolean,
            # the ON DELETE referential action (see @ref fk_actions), since SqlUtil 3.11.0
            "on_delete": Type::String,
            # the ON UPDATE referential action (see @ref fk_actions), since SqlUtil 3.11.0
            "on_update": Type::String,
        };

        #! default trigger options
        /** currently this option is identical to @ref AbstractDatabase::CreationOptions
        */
        const TriggerOptions = AbstractDatabase::CreationOptions;

        #! default possible select options; can be extended by driver-specific modules
        /** The \c partition option accepts one canonical physical-partition name and restricts the table reference
            to that partition on drivers advertising supportsPartitionRead(). Unsupported drivers raise
            \c PARTITION-NOT-SUPPORTED rather than ignoring the qualifier. A partition qualifier cannot be applied
            to the derived table reference created by \c superquery.

            @see @ref select_option_hash for more information on the default possible select options; see
            driver-specific information for any additional select options supported by the driver-specific module
        */
        const hash<auto> SelectOptions = {
            "alias": Type::String,
            "comment": Type::String,
            "hint": Type::String,
            "columns": Type::NothingType,
            "where": "hash/list",
            "orderby": "softstringinthashlist",
            "desc": Type::Boolean,
            "limit": Type::Int,
            "offset": Type::Int,
            "join": Type::Hash,
            "groupby": "softstringinthashlist",
            "having": Type::Hash,
            "superquery": Type::Hash,
            "forupdate": Type::Boolean,
            "forupdate_no_key": Type::Boolean,
            "forshare": Type::Boolean,
            # the lock wait of a locking select (since SqlUtil 3.11.0)
            "lock_wait": Type::NothingType,
            "partition": Type::String,
            # set operators (since SqlUtil 3.11.0)
            "union": "hash/list",
            "union_all": "hash/list",
            "intersect": "hash/list",
            "except": "hash/list",
            # recursive queries (since SqlUtil 3.11.0)
            "recursive": Type::Hash,
        };

        #! the keys of the @ref select_option_recursive "recursive" select option
        /** @since %SqlUtil 3.11.0
        */
        const hash<string, bool> RecursiveQueryKeys = {
            "name": True,
            "columns": True,
            "anchor": True,
            "step": True,
            "union": True,
            "depth": True,
            "max_depth": True,
        };

        #! the select options that cannot be combined with the @ref select_option_recursive "recursive" select option
        /** @since %SqlUtil 3.11.0
        */
        const list<string> RecursiveQueryRefusedOptions = ("superquery", "forupdate", "forupdate_no_key",
            "forshare", "lock_wait", "partition");

        #! the select options that the anchor and the step of a recursive query cannot have
        /** @since %SqlUtil 3.11.0
        */
        const list<string> RecursiveQueryMemberRefusedOptions = ("recursive", "superquery", "forupdate",
            "forupdate_no_key", "forshare", "lock_wait", "orderby", "desc", "limit", "offset", "union", "union_all",
            "intersect", "except");

        #! the default name of the common table expression of a recursive query
        /** @since %SqlUtil 3.11.0
        */
        const string RecursiveQueryDefaultName = "rcte";

        #! the Qore type names that a cast in the anchor of a recursive query can give, and their types
        /** @since %SqlUtil 3.11.0
        */
        const hash<string, string> RecursiveQueryCastTypes = {
            "integer": Type::Int,
            "int": Type::Int,
            "number": Type::Number,
            "float": Type::Float,
            "string": Type::String,
            "date": Type::Date,
            "binary": Type::Binary,
            "boolean": Type::Boolean,
            "bool": Type::Boolean,
        };

        #! the set operator select options and their SQL keywords in standard SQL
        /** @see @ref select_option_set_operators

            @since %SqlUtil 3.11.0
        */
        const hash<string, string> SetOperatorSql = {
            "union": "union",
            "union_all": "union all",
            "intersect": "intersect",
            "except": "except",
        };

        #! the select options that apply to the combined result of a select with set operators
        /** @since %SqlUtil 3.11.0
        */
        const list<string> SetOperationResultOptions = ("orderby", "desc", "limit", "offset", "orderby_no_unique");

        #! alignment omission options
        const hash<string, bool> TableOmissionOptions = {
            "indexes": True,
            "foreign_constraints": True,
            "triggers": True,
        };

        #! table creation options
        /** currently this option is a combination of @ref SqlUtil::AbstractTable::IndexOptions and @ref AbstractDatabase::CreationOptions plus the following:
            - \c omit: a list pf attributes to omit; possible values are: \c indexes, \c foreign_constraints, \c triggers (see @ref TableOmissionOptions)
        */
        const TableCreationOptions = IndexOptions + AbstractDatabase::CreationOptions + {
            "omit": "softstringlist",
        };

        #! table alignment options
        /** currently this option is a combination of @ref SqlUtil::AbstractTable::TableCreationOptions and the following options:
            - @c timestamp_source_zones: a hash keyed by target table, then target column, giving the source zone
              of wall-clock values; see @ref sqlutil_timestamp_alignment
            - \c column_map: (@ref hash_type) a hash for automatically renaming columns; if the source name (key) exists and the target name (value) does not exist, then the source column is automatically renamed
            - \c index_map: (@ref hash_type) a hash for automatically renaming indexes; if the source name (key) exists and the target name (value) does not exist, then the source index is automatically renamed
            - \c constraint_map: (@ref hash_type) a hash for automatically renaming constraints; if the source name (key) exists and the target name (value) does not exist, then the source constraint is automatically renamed
            - \c trigger_map: (@ref hash_type) a hash for automatically renaming triggers; if the source name (key) exists and the target name (value) does not exist, then the source trigger is automatically renamed
            - \c db_table_cache: (@ref SqlUtil::Tables "Tables") an optional table cache for maintaining tables in the database and foreign key relationships between tables
            - \c force: (\c bool_type) if @ref True "True" and supported by the driver and object, any objects dropped will be dropped with \c FORCE or \c CASCADE options
            - \c foreign_constraint_alignment:
              (@ref SqlUtil::SchemaForeignConstraintAlignment "SchemaForeignConstraintAlignment") the foreign constraints of the tables of a schema alignment; set by
              @ref SqlUtil::AbstractDatabase::getAlignSql() "AbstractDatabase::getAlignSql()"
        */
        const AlignTableOptions = TableCreationOptions + {
            "timestamp_source_zones": Type::Hash,
            "column_map": Type::Hash,
            "index_map": Type::Hash,
            "constraint_map": Type::Hash,
            "trigger_map": Type::Hash,
            "db_table_cache": "Tables",
            "force": Type::Boolean,
            "foreign_constraint_alignment": "SchemaForeignConstraintAlignment",
        };

        #! Table description options
        /** this option is made up of the following keys:
            - \c columns: (@ref column_desc_hash "column description hash") a hash<auto> describing the column
            - \c primary_key : (@ref pk_desc_hash "primary key description hash") a hash<auto> describing the primary key for the table
            - \c indexes: (@ref index_desc_hash "index description hashes") a hash<auto> describing the indexes on the table
            - \c triggers: a hash of trigger information keyed by trigger name; the values are the trigger source code; since triggers are driver-dependent, a driver-independent table description would include trigger hashes under the \c drivers key and the driver key name under that
            - \c foreign_constraints: (@ref fk_desc_hash "foreign constraint hashes") a hash<auto> describing the foreign constraints on the table
            - \c check_constraints: on PostgreSQL and Oracle, check expressions keyed by constraint name (see @ref table_desc_hash)
            - \c unique_constraints: (@ref uk_desc_hash "unique constraint hashes") a hash<auto> describing the unique constraints on the table
            - \c comment: (@ref string_type) the comment of the table, on databases whose driver supports table
              comments (see @ref SqlUtil::AbstractTable::supportsTableComments() "supportsTableComments()"); it is
              ignored on others (since SqlUtil 3.11.0)
            - \c partition_strategy: (@ref SqlUtil::PartitionStrategy "partition strategy hash") a hash<auto>
              describing the table's partitioning strategy
            - \c partitions: a hash of @ref SqlUtil::PartitionSpec "partition specification hashes" keyed by
              partition name
            - \c table_cache: (@ref SqlUtil::Tables "Tables") an optional table cache for maintaining cached tables and foreign key relationships between tables

            @see @ref table_desc_hash
        */
        const hash<auto> TableDescriptionHashOptions = {
            "columns": Type::Hash,
            "primary_key": Type::Hash,
            "indexes": Type::Hash,
            "triggers": Type::Hash,
            "foreign_constraints": Type::Hash,
            "unique_constraints": Type::Hash,
            "partition_strategy": Type::Hash,
            "partitions": Type::Hash,
            "check_constraints": Type::Hash,
            "table_cache": "Tables",
            "comment": Type::String,
        };

        #! partition strategy options
        /** @since SqlUtil 3.0.0
        */
        const hash<auto> PartitionStrategyOptions = {
            "method": Type::String,
            "columns": "softstringlist",
            "auto": Type::Hash,
            "driver": Type::Hash,
            "subpartition": Type::Hash,
        };

        #! the keys of a partition specification whose values are written into the DDL as they are (qore#9135)
        /** The \c driver key of a specification is merged into it before they are read (its keys are those of the
            specification), so it is checked with them

            @since SqlUtil 3.12.0
        */
        const list<string> PartitionSqlFragmentKeys = ("bound_from_sql", "bound_to_sql", "bound_sql", "values_sql");

        #! partition specification options
        /** @since SqlUtil 3.0.0
        */
        const hash<auto> PartitionSpecOptions = {
            "name": Type::String,
            "method": Type::String,
            "columns": "softstringlist",
            "bound_from": Type::NothingType,
            "bound_to": Type::NothingType,
            "bound_from_sql": Type::String,
            "bound_to_sql": Type::String,
            "bound_sql": Type::String,
            "values": Type::List,
            "values_sql": Type::String,
            "modulus": Type::Int,
            "remainder": Type::Int,
            "is_default": Type::Boolean,
            "subpartitions": Type::Hash,
            "schema": Type::String,
            "relation_name": Type::String,
            "sql_name": Type::String,
            "driver": Type::Hash,
        };

        #! options for getDescriptionHash()
        /** @since SqlUtil 3.0.0
        */
        const hash<auto> GetDescriptionOptions = {
            "with_partitions": Type::Boolean,
        };

        #! common partition DDL callback options
        /** These options apply to partition SQL generators and direct executors.  A direct executor calls the
            callbacks once and executes the returned SQL itself unless both \c sql_callback and
            \c sql_callback_executed are set, which indicates that the callback performed the execution.

            @since SqlUtil 3.0.0
        */
        const PartitionCallbackOptions = AbstractDatabase::CallbackOptions;

        #! partition creation options; drivers can extend this contract
        /** @since SqlUtil 3.0.0
        */
        const PartitionCreationOptions = PartitionCallbackOptions;

        #! partition drop, truncate, and detach options; drivers can extend each operation's contract
        /** @since SqlUtil 3.0.0
        */
        const PartitionLifecycleOptions = PartitionCallbackOptions;

        #! partition exchange options; drivers can extend this contract
        /** The \c validate option defaults to @ref True "True".  Drivers that cannot disable validation reject
            @ref False "False" rather than silently weakening or ignoring the request.

            @since SqlUtil 3.0.0
        */
        const PartitionExchangeOptions = PartitionCallbackOptions + {
            "validate": Type::Boolean,
        };

        #! Column description options
        /** this option is made up of the following keys:
            - \c qore_type: (@ref string_type) a qore type string that will be converted to a native DB type with some default conversion
            - \c native_type: (@ref string_type) the native database column type; if both \c native_type and \c qore_type are given then \c native_type is used
            - \c size: (@ref int_type) for data types requiring a size component, the size; for numeric columns this represents the precision for example
            - \c scale: (@ref int_type) for numeric data types, this value gives the scale
            - \c default_value: the default value for the column
            - \c default_value_native: a boolean flag to say if a \c default_value should be validated against table column type (False) or used as it is (True) to allow to use DBMS native functions or features. Defaults to False. It is strongly recommended to use \c default_value_native for \c default_value in \c driver specific sub-hash to avoid non-portable schema hashes
            - \c comment: (@ref string_type) an optional comment for the column
            - \c notnull: if the column should have a "not null" constraint on it; if missing the default value is @ref False "False"
            - \c driver: this key can optionally contain a hash keyed by driver name which contains a hash of values that will be added to the column description hash before processing; this way a column description hash can contain all the information required for the column including driver-specific options; any driver-specific options will overwrite values in the top level of the hash if there are duplicate hash keys, see below for an example
            @see @ref column_desc_hash
        */
        const hash<auto> ColumnDescOptions = {
            "qore_type": Type::String,
            "native_type": Type::String,
            "size": Type::Int,
            "scale": Type::Int,
            "default_value": Type::NothingType,
            "default_value_native": Type::Boolean,
            "identity": Type::Boolean,
            "identity_start": Type::Int,
            "identity_increment": Type::Int,
            "identity_generation": Type::String,
            "comment": Type::String,
            "notnull": Type::Boolean,
            "driver": Type::Hash,
        };

        #! additional column description keys valid when describing columns in a @ref table_desc_hash "table description hash"
        /** the following keys are valid in a @ref table_desc_hash "table description hash" in addition to any \c SqlUtil::AbstractTable::ColumnDescOptions "AbstractTable::ColumnDescOptions":
            - \c notnull: (\c bool_type) if @ref True "True" then the column will have a not null constraint
        */
        const hash<auto> AdditionalColumnDescOptions = {
            "notnull": Type::Boolean,
        };

        #! Column options; this is currently empty and can be extended in database-specific modules
        const hash<auto> ColumnOptions = {};

        #! generic SQL data operation callbacks
        /** The following keys can be set for this option:
            - \c sqlarg_callback: see @ref sqlarg_callback
            - \c tablecode: a closure taking an AbstractDatasource and a string table name and returning an
              AbstractTable object for late resolution of table names in joins
        */
        const hash<string, string> SqlDataCallbackOptions = {
            "sqlarg_callback": "code",
            "tablecode": "code",
        };

        #! generic SQL create-as-select options
        /** This option is comprised of @ref AbstractDatabase::CreationOptions plus
            @ref SqlUtil::AbstractTable::SqlDataCallbackOptions.
        */
        const CreateAsSelectOptions = AbstractDatabase::CreationOptions + SqlDataCallbackOptions;

        #! generic SQL table drop options
        /** This option is comprised of @ref AbstractDatabase::CallbackOptions plus the following keys:
            - \c if_exists: (\c bool_type) if @ref True "True" then a missing table is ignored
            - \c cascade: (\c bool_type) if @ref True "True" and supported by the underlying database driver,
              dependent objects are dropped with the table
            - \c cascade_constraints: (\c bool_type) if @ref True "True" and supported by the underlying database
              driver, dependent constraints are dropped with the table
            - \c force: (\c bool_type) legacy alias for the strongest driver-supported table drop behavior
        */
        const DropTableOptions = AbstractDatabase::CallbackOptions + (
            "if_exists": Type::Boolean,
            "cascade": Type::Boolean,
            "cascade_constraints": Type::Boolean,
            "force": Type::Boolean,
        );

        #! generic table statistics preference options
        /** This option is currently identical to @ref AbstractDatabase::CallbackOptions.
        */
        const StatsPreferencesOptions = AbstractDatabase::CallbackOptions;

        #! generic SQL insert options
        /** In addition to any @ref SqlDataCallbackOptions, the following keys can be set for this option:
            - \c returning: a list having elements of one of the two following types:
                - @ref string_type "string": column names to return the value inserted
                - @ref hash_type "hash": a hash having the following keys:
                  - \c "key": (required) the column name to return
                  - \c "type": (optional) the data type for the output placeholder buffer (ex: @ref Qore::Type::Number "Type::Number")

            - \c bulk: (@ref bool_type "bool") internal option used by
              @ref BulkSqlUtil::BulkInsertOperation "BulkInsertOperation" to indicate that \a row is a hash-of-lists
              block rather than a single row

            @note using \c "returning" with a database that does not support this clause will cause an exception to be thrown; see @ref SqlUtil::AbstractTable::hasReturning()
        */
        const InsertOptions = SqlDataCallbackOptions + {
            "returning": "stringhashlist",
            "bulk": "bool",
        };

        #! default upsert option keys
        /** The following keys can be set for this option:
            - \c commit_block: the number of changes made before an automatic commit is made for upsert methods that
              perform commits; a commit ends the results of all statements of the same datasource, so an iterator
              given to the method must not read from it, and upsertFromSelectCommit() holds all rows of a source table
              with the same datasource in memory: select only the columns to be written, or give the source table a
              datasource of its own, not the same one or a wrapper of it, to read the rows one by one
            - \c delete_others: if this option is @ref True "True", then the primary key values of the input data
              are kept as the input data is iterated; afterwards, every row of the table is read, and the rows whose
              primary key values are not those of an input row are deleted, so an empty input deletes every row.  The
              values are compared as values of their types (a date with its time zone, a number by its value); an
              input value that the database stores in another form (ex: a date in another time zone, a float with an
              integer value for an integer column, a string with trailing spaces) is looked up in the database, which
              compares it with the stored values; a value that the column rounds (ex: a date with microseconds in a
              column with whole seconds, or <tt>1.005</tt> in a column with two decimals) is converted to the type of
              the column for the comparison by the drivers whose database rounds such values (PostgreSQL, MySQL,
              Oracle and SQL Server, not Sybase), so that it is found as it was stored.  This operation
              allows tables to be completely synchronized by removing rows in the target table not present in the
              source table. This operation is expensive for large data sets.  The table must have a primary key, and
              each input row must have a plain value (not \c NULL, an operator, a list or an object) of each column
              of the primary key, or
              \c UPSERT-ERROR is raised; a row of list values (bulk DML: its first value is a list) gives the key of
              each of its rows, whose value of a key column is the element of the column's list, which must be as
              long as the first value, or the column's value if it is not a list; for an input row without one, the rows before it have been upserted (and
              committed with \c commit_block).
            - \c info_callback: see @ref upsert_info_callback
            - \c omit_update: allows for an asymmetrical upsert where a set of column values is inserted, but a
              smaller set is updated in case the unique key values are present in the target table; the value of this
              key should be set to the columns to omit in the update clause; a select-first upsert neither compares
              nor updates them; with every strategy, a row with no other column to update (as a row with only the
              key columns) does not update the row of its key (@ref UR_Unchanged), and is inserted if the key does not
              exist, except by an update-only upsert; a strategy that tries the insert first (insert-first,
              insert-only, and the merge statements of some drivers) raises the database's error if the row cannot be
              inserted (ex: a row without a value for a column that is \c NOT \c NULL without a default)
            - \c upsert_columns: a list of column names that identifies the unique index or constraint to use for the
              upsert operation
        */
        const hash<auto> UpsertOptions = {
            "commit_block": Type::Int,
            "delete_others": Type::Boolean,
            "info_callback": "code",
            "omit_update": "softstringlist",
            "upsert_columns": "softstringlist",
        };

        #! default insert option keys
        /** In addition to any @ref SqlDataCallbackOptions, the following keys can be set for this option:
            - \c info_callback: see @ref insert_info_callback
            - \c commit_block: the number of changes made before an automatic commit is made for insert methods that perform commits;
              a commit ends the results of all statements of the same datasource, so an iterator given to the method
              must not read from it
        */
        const InsertFromIteratorOptions = SqlDataCallbackOptions + {
            "info_callback": "code",
            "commit_block": Type::Int,
        };

        /** @defgroup upsert_options Upsert Strategy Codes
            These options are used with:
            - @ref SqlUtil::AbstractTable::getBulkUpsertClosure()
            - @ref SqlUtil::AbstractTable::getUpsertClosure()
            - @ref SqlUtil::AbstractTable::getUpsertClosureWithValidation()
            - @ref SqlUtil::AbstractTable::upsert()
            - @ref SqlUtil::AbstractTable::upsertCommit()
            - @ref SqlUtil::AbstractTable::upsertFromIterator()
            - @ref SqlUtil::AbstractTable::upsertFromIteratorCommit()
            - @ref SqlUtil::AbstractTable::upsertFromSelect()
            - @ref SqlUtil::AbstractTable::upsertFromSelectCommit()

            to specify the upsert strategy when synchronizing table data
        */
        #/@{
        #! Upsert option: insert first, if the insert fails, then update
        /** with this option an insert is attempted, and if it fails due to a duplicate row, then the row with the upsert key is
            updated; if no row has the upsert key, the duplicate is on another unique key, and the database's exception for it is
            raised; with this upsert strategy, the following row result codes are possible:
            - @ref UR_Inserted
            - @ref UR_Verified (the only value returned by certain drivers with optimized upsert implementations)
            - @ref UR_Unchanged (a row with no column to update whose key exists; see the \c omit_update option)
        */
        const UpsertInsertFirst = 1;

        #! Upsert option: update first, if the update fails, then insert
        /** with this option an update is attempted, and if it fails due to a missing row, then an insert is performed; with
            this upsert strategy, the following row result codes are possible:
            - @ref UR_Inserted
            - @ref UR_Verified (the only value returned by certain drivers with optimized upsert implementations)
            - @ref UR_Unchanged (a row with no column to update whose key exists; see the \c omit_update option)
        */
        const UpsertUpdateFirst = 2;

        #! Upsert option: select first, if the row is unchanged, do nothing, if it doesn't exist, insert, otherwise update
        /** with this option the row is selected, if it doesn't exist, an insert is made, and an update is made only if the
            values are different. A present column with @c NOTHING binds as SQL NULL. Oracle also stores
            the empty string as NULL. Changing between NULL and zero, false or a non-NULL empty string now
            updates the row and can fire update triggers. The following row result codes are possible:
            - @ref UR_Inserted
            - @ref UR_Updated
            - @ref UR_Unchanged
        */
        const UpsertSelectFirst = 3;

        #! Upsert option: if the target table is empty, use @ref UpsertInsertFirst, otherwise use @ref UpsertUpdateFirst
        /** With this upsert strategy, the following row result codes are possible:
            - @ref UR_Inserted
            - @ref UR_Verified (the only value returned by certain drivers with optimized upsert implementations)
            - @ref UR_Unchanged (a row with no column to update whose key exists; see the \c omit_update option)
        */
        const UpsertAuto = 4;

        #! Upsert option: insert if the row does not exist, otherwise ignore
        /** A row is ignored only if a row with its upsert key exists; a conflict with another unique key raises the database's
            exception.  With this upsert strategy, the following row result codes are possible:
            - @ref UR_Inserted
            - @ref UR_Unchanged
        */
        const UpsertInsertOnly = 5;

        #! Upsert option: update if the row exists, otherwise ignore
        /** With this upsert strategy, the following row result codes are possible:
            - @ref UR_Verified
            - @ref UR_Unchanged
        */
        const UpsertUpdateOnly = 6;

        #! hash mapping upsert strategy codes to a text description
        /** @see @ref UpsertStrategyDescriptionMap for a reverse mapping
        */
        const hash<string, string> UpsertStrategyMap = {
            UpsertInsertFirst: "UpsertInsertFirst",
            UpsertUpdateFirst: "UpsertUpdateFirst",
            UpsertSelectFirst: "UpsertSelectFirst",
            UpsertAuto: "UpsertAuto",
            UpsertInsertOnly: "UpsertInsertOnly",
            UpsertUpdateOnly: "UpsertUpdateOnly",
        };

        #! hash mapping upsert strategy descriptions to upsert strategy codes
        /** @see @ref UpsertStrategyMap for a reverse mapping
        */
        const hash<auto> UpsertStrategyDescriptionMap = {
            "UpsertInsertFirst": UpsertInsertFirst,
            "UpsertUpdateFirst": UpsertUpdateFirst,
            "UpsertSelectFirst": UpsertSelectFirst,
            "UpsertAuto": UpsertAuto,
            "UpsertInsertOnly": UpsertInsertOnly,
            "UpsertUpdateOnly": UpsertUpdateOnly,
        };
        #/@}

        /** @defgroup upsert_results Upsert Result Codes
            @see @ref UpsertResultMap and @ref UpsertResultDescriptionMap
        */
        #/@{
        #! row was inserted
        const UR_Inserted = 1;

        #! row was updated unconditionally (not returned with @ref UpsertSelectFirst)
        const UR_Verified = 2;

        #! row was updated because it was different (only possible with @ref UpsertSelectFirst)
        const UR_Updated = 3;

        #! row was unchanged (with @ref UpsertSelectFirst, @ref UpsertInsertOnly, and @ref UpsertUpdateOnly, and with any strategy for a row with no column to update whose key exists)
        const UR_Unchanged = 4;

        #! row was deleted (only possible with batch upsert methods such as @ref AbstractTable::upsertFromIterator() where \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others is @ref True "True")
        const UR_Deleted = 5;
        #/@}

        #! hash mapping upsert results to a description
        /** @see @ref UpsertResultDescriptionMap for a reverse mapping
        */
        const hash<string, string> UpsertResultMap = {
            UR_Inserted: "inserted",
            UR_Verified: "verified",
            UR_Updated: "updated",
            UR_Unchanged: "unchanged",
            UR_Deleted: "deleted",
        };

        #! hash mapping upsert descriptions to codes
        /** @see @ref UpsertResultMap for a reverse mapping
        */
        const hash<auto> UpsertResultDescriptionMap = {
            "inserted": UR_Inserted,
            "verified": UR_Verified,
            "updated": UR_Updated,
            "unchanged": UR_Unchanged,
            "deleted": UR_Deleted,
        };

        #! maps upsert result codes to single letter symbols
        const hash<string, string> UpsertResultLetterMap = {
            UR_Inserted: "I",
            UR_Verified: "V",
            UR_Updated: "U",
            UR_Unchanged: ".",
            UR_Deleted: "X",
        };
    }

    private {
        #! the table's name
        string name;
        #! column description object
        /** This and the other description members below are assigned with the opaque reference
            operator \c "@=": the table owns them as it always has, but the collector does not
            follow the edge.  A table's descriptions are a deep graph - every column, index,
            constraint and trigger is an object, and an index or constraint holds a
            @ref SqlUtil::Columns "Columns" object of its own - and following it made every
            dereference of a table scan all of it, including for a table cached and shared
            between threads.  Nothing reachable only through these edges can be collectable
            garbage: a description belongs to exactly one table and holds no reference back to
            it, so it is released with the table by its reference count.
        */
        Columns columns;
        #! primary key description
        /** Held with \c "@="; see @ref columns.
        */
        AbstractPrimaryKey primaryKey;
        #! index descriptions
        /** Held with \c "@="; see @ref columns.
        */
        Indexes indexes;
        #! foreign constraints description
        /** Held with \c "@="; see @ref columns.
        */
        ForeignConstraints foreignConstraints;
        #! constraint descriptions
        /** Held with \c "@="; see @ref columns.
        */
        Constraints constraints;
        #! trigger descriptions
        /** Held with \c "@="; see @ref columns.
        */
        Triggers triggers;
        #! partitioning strategy
        *PartitionStrategy partitionStrategy;
        #! partition descriptions keyed by canonical partition name
        hash<string, PartitionInfo> partitions;
        #! True if the partition strategy cache has been loaded
        bool partitionStrategyLoaded = False;
        #! True if the partition list cache has been loaded
        bool partitionsLoaded = False;
        #! native case option
        bool native_case = False;
        #! in database
        bool inDb = False;
        #! manual edits
        bool manual = False;

        # The template explicitly manages named checks, including an empty set.
        bool has_check_description = False;

        #! True if the object stands for the common table expression of a recursive query
        /** Its SQL name is its name as an identifier, without a schema (see @ref select_option_recursive)

            @since %SqlUtil 3.11.0
        */
        bool recursive_cte = False;

        #! the comment of the table, once it is known (see table_comment_known)
        /** @since %SqlUtil 3.11.0
        */
        *string table_comment;
        #! True if the comment of the table is known: given by a description, or read from the database
        /** @since %SqlUtil 3.11.0
        */
        bool table_comment_known = False;

        #! temporary-table scope; @ref nothing "NOTHING" for a normal (non-temporary) table
        /** set to @ref SqlUtil::TT_Transaction or @ref SqlUtil::TT_Session when this object represents a
            temporary table created with @ref SqlUtil::AbstractDatabase::createTempTable()

            @since %SqlUtil 3.1
        */
        *string temp_scope;
        #! @ref True "True" if this is a pre-created (schema-managed) temporary table; no runtime DDL is issued
        /** @since %SqlUtil 3.1
        */
        bool temp_precreated = False;
    }

    private:internal {
        # the custom column operators, which only addCustomCopOperator() adds after its check of SQL text: a subclass
        # does not write it (qore#9135)
        hash m_customCopMap = {};

        # True if the object was created while code without access of its own to the application's data was served
        # (qore#8947): such code may not use it in a query of another table of its connection as a table that it was
        # given (see getSubtableFromObject()).  An object that the library creates for such code is owned by no
        # sandbox, so its creation is recorded here: when it is constructed and when it is deserialized (a transient
        # member is never taken from the data), and copy() keeps it
        transient bool created_for_confined = sqlutil_caller_lacks_host_data_access();

        # the ID of the Program whose code created the object for such code with a datasource that the code gave
        # itself (qore#8947), if any: a template table, a table that a Tables cache or a schema alignment created
        # with the datasource given to it, or a target table that the table cache of such an object gets for that
        # code (the internal option "caller_datasource" of getTable()).  That code reaches every table of the
        # connection by its name with the datasource, so the table caches of the foreign constraints of the object
        # get the target tables for it as for other code (see callerGaveDatasource()); other code that holds the
        # object gets nothing more from it, as the exemption belongs to the code, not to the object.  A copy keeps it
        # (the members of the object are copied); an object that is deserialized is not such an object
        transient *int caller_datasource_pgm;

        # True while the object takes a description that the library wrote itself (setupLibraryTableIntern()): its
        # SQL fragments are not its caller's, so they are not checked as the caller's (qore#9135)
        bool library_description = False;

        # True once a description object of this table is shared with another table, or the other table's with this
        # table (qore#8947; see sharesDescriptionsWith()): a table cache of tables of one connection and owner, or a
        # copy of the table (copy()); the table's owner and connection are not changed then (see ownerChanging()), as
        # the other table's description objects would be reached through it under another owner or connection.  A
        # copy keeps it (the members of the object are copied)
        transient bool shares_descriptions = False;

        # True once the owner or the connection of this table changed while the table had description objects
        # (qore#8947; see ownerChanging()): code may hold them from the earlier owner or connection, so the table
        # shares no description object with another table any more.  A copy keeps it
        transient bool pair_changed = False;
    }

    #! creates the object; private constructor
    /** @param nds the AbstractDatasource for the connection to the database
        @param nname the name of the table
        @param nopts an optional hash of options for the table creation string; see
        @ref SqlUtil::AbstractTable::TableOptions for common options; each driver can support additional
        driver-specific options

        @throw OPTION-ERROR invalid or unsupported option passed
    */
    private constructor(AbstractDatasource nds, string nname, *hash nopts)
            : AbstractSqlUtilBase(nds, nopts ? nopts - "template" : NOTHING) {
        name = nname;
        # "template" is internal: set by the constructors of template tables (see getTable()); it is neither
        # validated nor kept, as its value is the template cache, which holds the table
        doTableOptions(nopts ? nopts - "template" : NOTHING);
    }

    #! copies the object
    /** @note The copy shares description objects with the table that was copied if the table had an index or a foreign
        constraint, or a key (its primary key or a unique constraint) that recorded a foreign constraint of another
        table (the copy keeps the columns and constraints of the indexes, the targets of the foreign constraints and the
        recorded foreign constraints), so neither changes its connection afterwards (see setDatasource(); since %SqlUtil
        3.12.0); a table that has none of them is not affected, as its columns, its primary key and its other
        constraints are copied (ex: a table with only a primary key after cache()).  A copy made by code that may not
        change the table without the database (see @ref sqlutil_sandbox_object_changes) shares no description object
        with it, and the table is not changed (since %SqlUtil 3.12.0)
    */
    copy(AbstractTable old) {
        # a copy of an object that was created for code without access of its own to the application's data, or a copy
        # made for such code, is such an object as well (qore#8947)
        created_for_confined = old.created_for_confined || sqlutil_caller_lacks_host_data_access();
        # the copy would share description objects of the old table (qore#8947): the containers copy the objects
        # that they hold, but those copies keep the objects that they refer to (see AbstractIndex::copy()), so the
        # copy shares its indexes' columns and constraints, its foreign constraints' targets and the source
        # constraints that its keys recorded (foreign constraints of other tables, also description copies that
        # are not marked as sharing); the copy of a primary key, unique constraint or check constraint without
        # source constraints shares nothing, as it copies its columns (see AbstractHashContainer::copy()), and an
        # empty container holds nothing.
        # The library's own working copy (getAlignSql()) and a copy that code makes that may not change the old table
        # without the database share none: the working copy's changes (ex: a renamed column) must not change the old
        # table, and marking the old table as sharing would change it (its owner could not move it any more);
        # otherwise both tables are marked as sharing, so neither changes its owner or its connection (see
        # ownerChanging())
        bool working_copy = AbstractTable::isWorkingCopyOf(old);
        # final methods decide it, which a subclass of a container or of a constraint does not reimplement
        bool shares = !sqlutil_description_copy() && ((indexes && indexes.holdsEntries())
            || (foreignConstraints && foreignConstraints.holdsEntries())
            || (primaryKey && primaryKey.hasSourceConstraints())
            || (constraints && constraints.hasSourceConstraints()));
        bool isolated = shares && (working_copy || !old.callerMayUseConnection());
        # copy container objects; an isolated copy copies the description objects that they hold as well
        if (columns)
            columns @= isolated ? cast<Columns>(AbstractTable::copyDescription(columns)) : columns.copy();
        if (primaryKey)
            primaryKey @= isolated ? cast<AbstractPrimaryKey>(AbstractTable::copyDescription(primaryKey))
                : primaryKey.copy();
        if (indexes)
            indexes @= isolated ? cast<Indexes>(AbstractTable::copyDescription(indexes)) : indexes.copy();
        if (foreignConstraints)
            foreignConstraints @= isolated
                ? cast<ForeignConstraints>(AbstractTable::copyDescription(foreignConstraints))
                : foreignConstraints.copy();
        if (constraints)
            constraints @= isolated ? cast<Constraints>(AbstractTable::copyDescription(constraints))
                : constraints.copy();
        if (triggers)
            triggers @= isolated ? cast<Triggers>(AbstractTable::copyDescription(triggers)) : triggers.copy();
        if (partitionStrategy) {
            hash<PartitionStrategy> ps(partitionStrategy);
            partitionStrategy = ps;
        }
        if (partitions) {
            hash<string, PartitionInfo> ph(partitions);
            partitions = ph;
        }
        partitionStrategyLoaded = old.partitionStrategyLoaded;
        partitionsLoaded = old.partitionsLoaded;

        if (isolated) {
            # the copy holds description copies only
            shares_descriptions = False;
        } else if (shares) {
            shares_descriptions = True;
            old.shares_descriptions = True;
        }

        # the copied indexes support the copied constraints, not those of the table that was copied, so that a
        # constraint renamed or dropped with its index in the copy is the one that the index supports; the constraint
        # of each index is found from the index of the table that was copied, as an isolated copy's index holds a copy
        # of it; the entries are read from the contained hashes, as a subclass of a container does not inherit its
        # memberGate()
        if (indexes) {
            foreach hash<auto> ii in (indexes.getHash().pairIterator()) {
                AbstractIndex ix = ii.value;
                *AbstractIndex oix = old.indexes.getHash(){ii.key};
                if (!oix) {
                    continue;
                }
                *AbstractColumnSupportingConstraint c = oix.getSupportingConstraint();
                if (c) {
                    if (old.primaryKey && c == old.primaryKey) {
                        ix.setSupportingConstraint(primaryKey);
                    } else if (old.constraints) {
                        foreach hash<auto> i in (old.constraints.getHash().pairIterator()) {
                            if (i.value == c) {
                                ix.setSupportingConstraint(cast<AbstractColumnSupportingConstraint>(
                                    constraints.getHash(){i.key}));
                                break;
                            }
                        }
                    }
                }
                *AbstractForeignConstraint fk = oix.getForeignConstraint();
                if (fk && old.foreignConstraints) {
                    foreach hash<auto> i in (old.foreignConstraints.getHash().pairIterator()) {
                        if (i.value == fk) {
                            ix.setSupportingConstraint(cast<AbstractForeignConstraint>(
                                foreignConstraints.getHash(){i.key}));
                            break;
                        }
                    }
                }
            }
        }

        copyImpl(old);
    }

    # makes the library's own working copy of this table, which no other code reaches (qore#8947): the copy holds
    # description copies, so what the library changes in it does not change this table, which it does not mark as
    # sharing (see copy())
    private:internal AbstractTable workingCopy() {
        *AbstractTable old = sqlutil_working_copy_of;
        sqlutil_working_copy_of = self;
        on_exit sqlutil_working_copy_of = old;
        return self.copy();
    }

    # if the copy of the given table is the library's own working copy (see workingCopy()); only the first copy of the
    # table is (qore#8947)
    private:internal static bool isWorkingCopyOf(AbstractTable old) {
        if (sqlutil_working_copy_of !== old) {
            return False;
        }
        remove sqlutil_working_copy_of;
        return True;
    }

    #! changes the datasource for the table; if the \c inDb flag is @ref True "True", then it is set to @ref False "False" by calling this method
    /** @par Example:
        @code{.py}
Table table(ds1, "table_name");
table.setDatasource(ds2);
table.create();
        @endcode

        @param nds the new datasource for the table

        @note it's generally not safe to call this method while SQL operations are in progress in other threads on the same table

        @throw PERMISSION-DENIED the calling code is restricted from database access, does not own this object (see
        @ref SqlUtil::AbstractSqlUtilBase::getDatasourceOwner() "getDatasourceOwner()") and is not library code (see
        @ref sqlutil_sandbox_object_changes; since %SqlUtil 3.12.0)
        @throw PERMISSION-DENIED the table shares description objects with another table, which would be reached
        through it on the other connection: a table of the same connection and owner in a table cache that recorded a
        foreign constraint between them, or a table and its copy made while the table had an index or a foreign
        constraint, or a key that recorded a foreign constraint of another table (see
        @ref sqlutil_sandbox_object_changes; since %SqlUtil 3.12.0)

        @note A table that has description objects shares none of them with another table after its connection
        changed (since %SqlUtil 3.12.0)
    */
    setDatasource(AbstractDatasource nds) {
        # code restricted from database access changes the connection only of a table that it created, as it gets the
        # connection (getDatasource()) only from such a table; the check is in this method itself, as it reads the frame
        # of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # the types of the key columns are read from the new datasource (issue #6676)
        remove upsert_key_casts;
        l.lock();
        on_exit l.unlock();

        if (nds != ds) {
            ownerChanging("setDatasource");
        }
        ds = nds;
        inDb = False;
        # the keys of another connection's driver are read again
        remove driver_option_keys;
        remove initial_server_version;
        setDatasourceImpl(nds);
    }

    #! hook called under @ref l when setDatasource() replaces the connection
    private setDatasourceImpl(AbstractDatasource nds) {
    }

    private doTableOptions(*hash<auto> nopts) {
        validateOptionsIntern("OPTION-ERROR", getTableOptions(), \nopts);
        if (nopts.native_case)
            native_case = True;
    }

    #! begins a transaction on the underlying @ref Qore::SQL::AbstractDatasource
    beginTransaction() {
        ds.beginTransaction();
    }

    #! Returns whether row writers can preserve concurrent foreign-key checks
    /** @return True if the driver supports the explicit @c forupdate_no_key select option
        @throw DBI-ERROR if server capability discovery fails
        @note This lock still excludes other row writers, deletes and key changes. It permits concurrent
            key-share locks, such as foreign-key checks, and is not a reservation for a later key change.
            The ordinary @c forupdate option retains its existing stronger behavior.
        @par Example
        A status writer can allow an independently committed audit to reference its existing parent row.
        @since SqlUtil 3.3.0
    */
    bool supportsNonKeyUpdateLocks() {
        return supportsNonKeyUpdateLocksImpl();
    }

    private bool supportsNonKeyUpdateLocksImpl() {
        return False;
    }

    #! Returns whether the driver supports shared row locks through the @ref select_option_forshare "forshare" select option
    /** @return @ref True if the driver supports the @c forshare select option (emitting @c FOR @c SHARE or
        @c LOCK @c IN @c SHARE @c MODE); @ref False if @c forshare raises @c FORSHARE-NOT-SUPPORTED

        @note Shared row locks allow concurrent transactions to hold shared locks on the same rows while
        excluding conflicting exclusive row locks and updates until the holding transaction ends.

        @since %SqlUtil 3.11.0
    */
    bool supportsSharedRowLocks() {
        return supportsSharedRowLocksImpl();
    }

    private bool supportsSharedRowLocksImpl() {
        return False;
    }

    #! Returns whether the driver supports database-enforced transaction, statement and lock deadlines
    /** @return True when @ref beginBoundedTransaction() is available
        @throw DBI-ERROR if server capability discovery fails
        @note PostgreSQL 17 and later support this capability. Unsupported drivers must not substitute
            application-side elapsed-time checks for database-enforced deadlines.
        @par Example
        A bounded maintenance operation checks this capability before requesting storage admission.
        @since SqlUtil 3.3.0
    */
    bool supportsBoundedTransactions() {
        return supportsBoundedTransactionsImpl();
    }

    #! Begins a new transaction with database-enforced execution limits
    /** The caller must obtain any storage admission before calling and own the complete transaction.
        Existing transactions and autocommit datasources are rejected. Limits last until commit or rollback;
        stricter existing session limits remain effective, and session defaults are never changed.

        @param lock_timeout_ms maximum time for each database lock acquisition, in milliseconds
        @param statement_timeout_ms maximum time for each database statement, in milliseconds
        @param transaction_timeout_ms maximum time in the database transaction, in milliseconds
        @return effective limits with keys \c lock_timeout_ms, \c statement_timeout_ms and \c transaction_timeout_ms
        @throw OPTION-ERROR unless 1 <= lock <= statement <= transaction <= 60000 milliseconds
        @throw TRANSACTION-ERROR for an existing transaction
        @throw AUTOCOMMIT-ERROR if the datasource has autocommit enabled
        @throw TRANSACTION-LIMIT-NOT-SUPPORTED if the driver/server lacks these three timeout facilities
        @throw TRANSACTION-LIMIT-EXCEEDED if the total budget expires during limit installation
        @throw DBI-ERROR if the transaction cannot be started or the limits cannot be installed
        @note The returned transaction limit subtracts time already spent installing the limits.
        @note Limits apply at the database, not to client transport latency. A transaction deadline may close
            its connection. The caller must roll back/reconcile and restart the complete operation, including
            admission and these limits; it must never continue partway through the failed transaction.
        @note These are native server timeouts, not an absolute wall-clock guarantee: interruption can be
            deferred in server critical sections, and PostgreSQL disables its transaction timer before the
            final commit record and WAL flush. Storage admission must separately budget rows, bytes and WAL.
        @note A callback, statement or savepoint that disables these limits or commits early violates this
            contract. The API does not authorize an operation, bound its rows/bytes/WAL, or resolve a lost commit reply.
        @par Example
        @code{.py}
table.beginBoundedTransaction(100, 1000, 5000);
on_error table.rollback();
# Lock and revalidate the admitted owner before executing the bounded mutation.
table.update({"part_period": target}, {"id": admitted_id});
table.commit();
        @endcode
        @since SqlUtil 3.3.0
    */
    hash<string, int> beginBoundedTransaction(int lock_timeout_ms, int statement_timeout_ms,
            int transaction_timeout_ms) {
        return beginBoundedTransactionIntern(lock_timeout_ms, statement_timeout_ms, transaction_timeout_ms, False);
    }

    #! Returns whether bounded maintenance transactions can establish fresh, complete read snapshots
    /** @return True if @ref beginBoundedMaintenanceTransaction() is supported
        @throw DBI-ERROR if capability discovery fails
        @note Unsupported drivers must not silently substitute their default isolation or visibility.
        @par Example
        A retention coordinator checks support before requesting its temporary-space reservation.
        @since SqlUtil 3.6.0
    */
    bool supportsBoundedMaintenanceTransactions() {
        return supportsBoundedMaintenanceTransactionsImpl();
    }

    #! Begins bounded maintenance with fresh statement snapshots and complete-row visibility
    /** Establishes READ COMMITTED, read/write operation and a driver guard against silently hidden
        rows before the first query. PostgreSQL sets transaction-local \c row_security=off, which raises
        an error instead of applying an otherwise applicable row policy; it does not bypass that policy.
        Commit and rollback restore the session's isolation, access and visibility defaults.

        @param lock_timeout_ms maximum database lock wait, in milliseconds
        @param statement_timeout_ms maximum database statement duration, in milliseconds
        @param transaction_timeout_ms maximum database transaction duration, in milliseconds
        @return effective limits with the same keys as @ref beginBoundedTransaction()
        @throw OPTION-ERROR for invalid or unordered limits
        @throw TRANSACTION-ERROR if a transaction already exists
        @throw AUTOCOMMIT-ERROR if the datasource has autocommit enabled
        @throw TRANSACTION-LIMIT-NOT-SUPPORTED if the complete maintenance capability is unavailable
        @throw TRANSACTION-LIMIT-EXCEEDED if the budget expires during setup
        @throw DBI-ERROR if isolation, visibility or deadline setup fails
        @note The caller must obtain real resource admission first and own commit, rollback and retry.
            All deadline and commit/WAL limitations of @ref beginBoundedTransaction() still apply.
            Later code must not disable the installed transaction settings. This API does not authorize
            writes, prove an ownership closure, reserve physical resources or reconcile a lost commit.
        @par Example
        A reserved tree mover begins maintenance, locks every owner/member and then re-reads the
        closure, observing children committed while it waited for those locks.
        @since SqlUtil 3.6.0
    */
    hash<string, int> beginBoundedMaintenanceTransaction(int lock_timeout_ms, int statement_timeout_ms,
            int transaction_timeout_ms) {
        return beginBoundedTransactionIntern(lock_timeout_ms, statement_timeout_ms, transaction_timeout_ms, True);
    }

    #! Begins offline maintenance with a separate finite transaction budget
    /** Establishes the same fresh snapshots, complete-row visibility and transaction-local settings as
        @ref beginBoundedMaintenanceTransaction(). Only the total transaction budget is extended;
        individual statements and lock waits remain limited to at most 60000 milliseconds.

        @param lock_timeout_ms maximum database lock wait, in milliseconds
        @param statement_timeout_ms maximum database statement duration, in milliseconds
        @param transaction_timeout_ms maximum database transaction duration, in milliseconds
        @return effective limits with the same keys as @ref beginBoundedTransaction()
        @throw OPTION-ERROR unless 1 <= lock <= statement <= 60000 and statement <= transaction <= 900000
        @throw TRANSACTION-ERROR if a transaction already exists
        @throw AUTOCOMMIT-ERROR if the datasource has autocommit enabled
        @throw TRANSACTION-LIMIT-NOT-SUPPORTED if bounded maintenance is unavailable
        @throw TRANSACTION-LIMIT-EXCEEDED if the budget expires during setup
        @throw DBI-ERROR if transaction setup fails
        @note The caller must exclude writers and competing maintenance for the entire offline operation,
            including recovery, and provision storage before starting. This API neither enforces that
            exclusion nor grants admission. Stricter session limits remain effective. All native deadline,
            commit/WAL and complete-transaction recovery caveats of @ref beginBoundedTransaction() apply.
        @par Example
        An offline schema upgrade validates indexed ranges under one exclusive table lock before
        committing a column replacement, with a 30-second statement and 15-minute transaction budget.
        @since SqlUtil 3.9.0
    */
    hash<string, int> beginBoundedOfflineMaintenanceTransaction(int lock_timeout_ms, int statement_timeout_ms,
            int transaction_timeout_ms) {
        return beginBoundedTransactionIntern(lock_timeout_ms, statement_timeout_ms, transaction_timeout_ms,
            True, 900000);
    }

    #! Begins an offline table rewrite whose only added limit is the database lock wait
    /** For offline schema maintenance where a single statement is proportional to the table size, such
        as a column type change that rewrites the table and rebuilds its indexes. Establishes the same fresh
        snapshots, complete-row visibility and transaction-local settings as
        @ref beginBoundedMaintenanceTransaction() and limits every lock wait, so a blocked rewrite fails
        instead of waiting indefinitely. No statement or transaction deadline is added; stricter session
        settings, including a session statement or transaction timeout, remain effective.

        @param lock_timeout_ms maximum database lock wait, in milliseconds
        @return effective limits with the same keys as @ref beginBoundedTransaction(); a statement or
            transaction value of 0 means that no deadline applies
        @throw OPTION-ERROR unless 1 <= lock <= 60000
        @throw TRANSACTION-ERROR if a transaction already exists
        @throw AUTOCOMMIT-ERROR if the datasource has autocommit enabled
        @throw TRANSACTION-LIMIT-NOT-SUPPORTED if bounded maintenance is unavailable
        @throw DBI-ERROR if transaction setup fails
        @note The caller must exclude writers and competing maintenance for the entire offline operation
            and provision storage for a complete copy of the rewritten relation before starting. Duration
            is not bounded. All commit/WAL and complete-transaction recovery caveats of
            @ref beginBoundedTransaction() apply.
        @par Example
        An offline schema upgrade converts a large table's column type in one transaction, waiting at most
        five seconds for the exclusive table lock, so ordinary background maintenance can be interrupted:
        @code{.py}
hash<string, int> limits = table.beginOfflineRewriteTransaction(5000);
on_error table.rollback();
foreach string sql in (table.getModifyColumnSql("part_period", new_definition)) {
    ds.exec(sql);
}
table.commit();
        @endcode
        @since SqlUtil 3.10.0
    */
    hash<string, int> beginOfflineRewriteTransaction(int lock_timeout_ms) {
        if (lock_timeout_ms < 1 || lock_timeout_ms > 60000) {
            throw "OPTION-ERROR", "an offline rewrite lock wait requires 1 <= lock <= 60000 ms";
        }
        if (ds.currentThreadInTransaction()) {
            throw "TRANSACTION-ERROR", "bounded transaction requires an idle datasource";
        }
        if (!supportsBoundedMaintenanceTransactions()) {
            throw "TRANSACTION-LIMIT-NOT-SUPPORTED", "the database driver does not support bounded transactions";
        }
        ds.beginTransaction();
        on_error ds.rollback();
        prepareBoundedMaintenanceTransactionImpl();
        return beginOfflineRewriteTransactionImpl(lock_timeout_ms);
    }

    private hash<string, int> beginBoundedTransactionIntern(int lock_timeout_ms, int statement_timeout_ms,
            int transaction_timeout_ms, bool maintenance, int maximum_transaction_ms = 60000) {
        if (lock_timeout_ms < 1 || statement_timeout_ms < lock_timeout_ms
                || statement_timeout_ms > 60000 || transaction_timeout_ms < statement_timeout_ms
                || transaction_timeout_ms > maximum_transaction_ms) {
            throw "OPTION-ERROR", sprintf("transaction limits require 1 <= lock <= statement <= 60000 and "
                "statement <= transaction <= %d ms", maximum_transaction_ms);
        }
        if (ds.currentThreadInTransaction()) {
            throw "TRANSACTION-ERROR", "bounded transaction requires an idle datasource";
        }
        if (!supportsBoundedTransactions() || (maintenance && !supportsBoundedMaintenanceTransactions())) {
            throw "TRANSACTION-LIMIT-NOT-SUPPORTED", "the database driver does not support bounded transactions";
        }
        ds.beginTransaction();
        on_error ds.rollback();
        if (maintenance) { prepareBoundedMaintenanceTransactionImpl(); }
        return beginBoundedTransactionImpl(lock_timeout_ms, statement_timeout_ms, transaction_timeout_ms);
    }

    private bool supportsBoundedMaintenanceTransactionsImpl() {
        return False;
    }

    private prepareBoundedMaintenanceTransactionImpl() {
        throw "TRANSACTION-LIMIT-NOT-SUPPORTED", "the database driver does not support bounded maintenance";
    }

    private bool supportsBoundedTransactionsImpl() {
        return False;
    }

    private hash<string, int> beginBoundedTransactionImpl(int lock_timeout_ms, int statement_timeout_ms,
            int transaction_timeout_ms) {
        throw "TRANSACTION-LIMIT-NOT-SUPPORTED", "the database driver does not support bounded transactions";
    }

    private hash<string, int> beginOfflineRewriteTransactionImpl(int lock_timeout_ms) {
        throw "TRANSACTION-LIMIT-NOT-SUPPORTED", "the database driver does not support bounded transactions";
    }

    #! commits the current transaction on the underlying @ref Qore::SQL::AbstractDatasource
    commit() {
        ds.commit();
    }

    #! rolls back the current transaction on the underlying @ref Qore::SQL::AbstractDatasource
    rollback() {
        ds.rollback();
    }

    #! returns @ref True "True" if the table has been read from or created in the database, @ref False "False" if not
    /** @par Example:
        @code{.py}
bool b = table.inDb();
        @endcode

        @return @ref True "True" if the table has been read from or created in the database, @ref False "False" if not

        @note this method only returns a flag if the object contains configuration already retrieved from the database, @see AbstractTable::checkExistence() for a method that will check the database if the table exists in case the table is not already known to exist in the database
    */
    bool inDb() {
        return inDb;
    }

    #! returns an iterator for all unique constraints on the table (including the primary key if any)
    /** @par Example:
        @code{.py}
map printf("unique constraint %s\n", $1.getName()), table.getUniqueConstraintIterator();
        @endcode

        @return an iterator for all unique constraints on the table (including the primary key if any)
    */
    Qore::AbstractIterator<AbstractConstraint> getUniqueConstraintIterator() {
        # Option C (qore#9562): borrowers of a lent Table may read its description; callers whose sandbox refuses SQL
        # text get an iterator over deep copies (qore#9135)
        Qore::AbstractIterator<AbstractConstraint> i = getUniqueConstraintIteratorIntern();
        if (!callerGetsDescriptionCopy()) {
            return i;
        }
        # an iterator over copies (qore#9135)
        list<AbstractConstraint> l = ();
        while (i.next()) {
            push l, AbstractTable::copyDescription(i.getValue());
        }
        return new ListIterator<AbstractConstraint>(l);
    }

    #! getUniqueConstraintIterator() without the check of the caller, for the library's own use (qore#8977)
    private:internal Qore::AbstractIterator<AbstractConstraint> getUniqueConstraintIteratorIntern() {
        bool lck = !l.lockOwner();
        if (lck)
            l.lock();
        on_exit if (lck)
            l.unlock();

        if (!manual) {
            getPrimaryKeyUnlocked();
            getConstraintsUnlocked();
        }

        list<AbstractConstraint> lst = ();
        if (!primaryKey.empty())
            lst += primaryKey;

        foreach AbstractConstraint c in (constraints.iterator()) {
            if (c instanceof AbstractUniqueConstraint)
                lst += c;
        }

        return lst.iterator();
    }

    #! drops the table from the database; releases the transaction lock after dropping the table
    /** @par Example:
        @code{.py}
table.dropCommit();
        @endcode

        @param opt optional drop options; see @ref SqlUtil::AbstractTable::DropTableOptions for more info

        @throw OPTION-ERROR invalid or unknown callback option

        @note Each statement of getDropSql() is committed on its own, and a failed statement is rolled back: a
        partitioned table whose driver drops each partition in its own statement (as PostgreSQL does) is dropped one
        partition per transaction, and so within the database's lock limits however many partitions it has.  A
        failure leaves the statements committed before it applied: with transactional DDL, what was dropped before
        the failure stays dropped, and a new drop finishes it.  On PostgreSQL, the drop of a partitioned table that
        an object outside it (such as a view or a foreign key of another table) depends on fails before any partition
        is dropped, unless the \c cascade or \c force option is given.  Use @ref drop() to execute without any
        transaction management, in the caller's transaction.
    */
    dropCommit(*hash<auto> opt) {
        on_error ds.rollback();
        # also when there is nothing to drop, the transaction is ended
        on_success ds.commit();
        foreach string sql in (getDropSql(opt)) {
            ds.execRaw(sql);
            ds.commit();
        }
        inDb = False;
    }

    #! drops the table from the database without any transaction management
    /** @par Example:
        @code{.py}
table.drop();
        @endcode

        @param opt optional drop options; see @ref SqlUtil::AbstractTable::DropTableOptions for more info

        @throw OPTION-ERROR invalid or unknown callback option

        @note Transaction management is normally not performed when dropping tables, however this method uses the
        Qore::SQL::AbstractDatasource::exec() method, which normally participates in acquiring a transaction lock for
        the underlying datasource object; therefore after this method executes normally the transaction lock will be
        dedicated to the calling thread.
    */
    drop(*hash<auto> opt) {
        map ds.execRaw($1), getDropSql(opt);
        inDb = False;
    }

    #! A legacy wrapper for drop()
    deprecated dropNoCommit(*hash<auto> opt) {
        drop(opt);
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

    #! returns the sql required to drop the table; reimplement in subclasses if necessary
    /** @par Example:
        @code{.py}
list l = table.getDropSql();
        @endcode

        @param opt optional drop options; see @ref SqlUtil::AbstractTable::DropTableOptions for more info

        @return a list of strings that can be used to drop the table and any other objects assocatied with the table
        (for example: PostgreSQL table trigger function(s))

        @throw OPTION-ERROR invalid or unknown callback option
    */
    softlist<auto> getDropSql(*hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropTableOptions(), \opt);
        if (opt.if_exists && !checkExistence()) {
            AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_NotFound, "table", getSqlName());
            return ();
        }
        cache();
        return AbstractDatabase::doCallback(opt, getDropSqlImpl(opt), AbstractDatabase::AC_Drop, "table",
            getSqlName());
    }

    #! truncates all the table data; releases the transaction lock after executing
    /** @par Example:
        @code{.py}
table.truncateCommit();
        @endcode

        @note The transaction is committed if successful or rolled back if an exception occurs; use @ref truncate() to
        execute without any transaction management
    */
    truncateCommit() {
        on_exit ds.commit();
        on_error ds.rollback();
        truncate();
    }

    #! truncates all the table data without any transaction management
    /** @par Example:
        @code{.py}
table.truncate();
        @endcode

        @note Transaction management may not be applied when truncating tables depending on the database driver (for
        example truncating tables in Oracle does not participate in transaction management), however this method uses
        the Qore::SQL::AbstractDatasource::exec() method, which normally participates in acquiring a transaction lock
        for the underlying datasource object; therefore after this method executes normally the transaction lock will
        be dedicated to the calling thread.
    */
    truncate() {
        # the SQL has no arguments, so no placeholder is read in it
        ds.execRaw(getTruncateSqlImpl());
        inDb = False;
    }

    #! A legacy warpper for truncate()
    deprecated truncateNoCommit() {
        truncate();
    }

    #! gets the SQL that can be used to truncate the table
    /** @par Example:
        @code{.py}
string sql = table.getTruncateSql();
        @endcode

        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common
        options; each driver can support additional driver-specific options

        @return the SQL that can be used to truncate the table

        @throw OPTION-ERROR invalid or unsupported option passed

        @see inDb() for a method that tells if the table is already in the database or not

        @note if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the
        changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for
        more information)
    */
    string getTruncateSql(*hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);
        return AbstractDatabase::doCallback(opt, getTruncateSqlImpl(), AbstractDatabase::AC_Truncate, "table", name);
    }

    #! Returns whether this database supports changing the logging mode of an existing table
    bool supportsTableLogging() {
        return False;
    }

    #! Returns the SQL to change this table's logging mode
    /** Oracle uses <tt>ALTER TABLE ... LOGGING</tt> or <tt>NOLOGGING</tt>. Disabling logging reduces redo for
        eligible direct-path operations. Conventional inserts still generate redo, and database or tablespace
        FORCE LOGGING takes precedence.

        PostgreSQL 9.5 and later use <tt>SET LOGGED</tt> or <tt>SET UNLOGGED</tt>. An unlogged table is
        truncated after a crash and its contents are not replicated to standbys. Changing persistence can
        rewrite the table and requires a table lock.

        Other drivers raise \c TABLE-LOGGING-NOT-SUPPORTED. Session logging settings and database-wide recovery
        modes have different scopes and cannot implement this table operation.

        @param enabled True for the database's logged mode, False for the reduced-logging mode described above
        @param opt optional @ref SqlUtil::AbstractDatabase::CallbackOptions "SQL and information callbacks"
        @return the ALTER TABLE statement for this table
    */
    string getSetLoggingSql(bool enabled, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", AbstractDatabase::CallbackOptions, \opt);
        return AbstractDatabase::doCallback(opt, getSetLoggingSqlImpl(enabled), AbstractDatabase::AC_Modify,
            "table logging", getSqlName());
    }

    #! Changes the table's logging mode with the caller managing the transaction
    /** See getSetLoggingSql() for each database's durability and recovery behavior. Oracle DDL commits implicitly. */
    setLogging(bool enabled) {
        ds.execRaw(getSetLoggingSql(enabled));
    }

    #! Changes the table's logging mode and releases the transaction
    /** Commits on success and rolls back on error. See getSetLoggingSql() for the effects on stored data. */
    setLoggingCommit(bool enabled) {
        on_success ds.commit();
        on_error ds.rollback();
        setLogging(enabled);
    }

    #! sets table statistics preferences and commits or rolls back the transaction
    /** @par Example:
        @code{.py}
table.setStatsPreferencesCommit({"incremental": True, "granularity": "AUTO"});
        @endcode

        @param preferences a hash keyed by statistics preference name
        @param opt optional callback options; see @ref SqlUtil::AbstractTable::StatsPreferencesOptions for more info

        This method does not return a value.

        @throw STATS-PREFERENCES-NOT-SUPPORTED the database driver does not support table statistics preferences
        @throw OPTION-ERROR invalid or unsupported option, or no preferences were provided

        @since SqlUtil 3.0.0
    */
    setStatsPreferencesCommit(hash<auto> preferences, *hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        setStatsPreferences(preferences, opt);
    }

    #! sets table statistics preferences without transaction management
    /** @par Example:
        @code{.py}
table.setStatsPreferences({"incremental": True, "granularity": "AUTO"});
        @endcode

        @param preferences a hash keyed by statistics preference name
        @param opt optional callback options; see @ref SqlUtil::AbstractTable::StatsPreferencesOptions for more info

        This method does not return a value.

        @throw STATS-PREFERENCES-NOT-SUPPORTED the database driver does not support table statistics preferences
        @throw OPTION-ERROR invalid or unsupported option, or no preferences were provided

        @since SqlUtil 3.0.0
    */
    setStatsPreferences(hash<auto> preferences, *hash<auto> opt) {
        map ds.execRaw($1), getSetStatsPreferencesSql(preferences, opt);
    }

    #! returns SQL to set table statistics preferences
    /** @par Example:
        @code{.py}
list<auto> sql = table.getSetStatsPreferencesSql({"incremental": True, "granularity": "AUTO"});
        @endcode

        @param preferences a hash keyed by statistics preference name
        @param opt optional callback options; see @ref SqlUtil::AbstractTable::StatsPreferencesOptions for more info

        @return a list of SQL strings that can be used to set table statistics preferences

        @throw STATS-PREFERENCES-NOT-SUPPORTED the database driver does not support table statistics preferences
        @throw OPTION-ERROR invalid or unsupported option, or no preferences were provided

        @since SqlUtil 3.0.0
    */
    list<auto> getSetStatsPreferencesSql(hash<auto> preferences, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getStatsPreferencesOptions(), \opt);
        if (!preferences) {
            throw "OPTION-ERROR", sprintf("%s: at least one table statistics preference is required", getDesc());
        }
        return AbstractDatabase::doCallback(opt, getSetStatsPreferencesSqlImpl(preferences),
            AbstractDatabase::AC_Modify, "table statistics preferences", getSqlName());
    }

    #! creates the table in the database; releases the transaction lock after creating the table
    /** @par Example:
        @code{.py}
table.createCommit();
        @endcode

        @param opt a hash of options for the SQL creation strings

        @note The transaction is committed if successful or rolled back if an exception occurs; use @ref create() to execute without any transaction management
    */
    createCommit(*hash<auto> opt) {
        on_exit ds.commit();
        on_error ds.rollback();
        create(opt);
    }

    #! creates the table with all associated properties (indexes, constraints, etc) without any transaction management
    /** @par Example:
        @code{.py}
table.create();
        @endcode

        @param opt a hash of options for the SQL creation strings

        @note Transaction management is normally not performed when creating tables, however this method uses the
        Qore::SQL::AbstractDatasource::exec() method, which normally participates in acquiring a transaction lock for
        the underlying datasource object; therefore after this method executes normally the transaction lock will be
        dedicated to the calling thread.

        @throw CREATE-TABLE-ERROR table has already been read from or created in the database
    */
    create(*hash<auto> opt) {
        if (inDb)
            throw "CREATE-TABLE-ERROR", sprintf("%s has already been read from or created in the database", getDesc());

        # get and execute all the creation strings
        map ds.execRaw($1), getCreateSql(opt);
        inDb = True;
        manual = False;
    }

    #! A legacy wrapper for create()
    deprecated createNoCommit(*hash<auto> opt) {
        create(opt);
    }

    #! returns @ref True "True" if this object represents a temporary table
    /** @return @ref True "True" if this object represents a temporary table created with
        @ref SqlUtil::AbstractDatabase::createTempTable(), @ref False "False" if not

        @since %SqlUtil 3.1
    */
    bool isTempTable() {
        return exists temp_scope;
    }

    #! returns @ref True "True" if this is a pre-created (schema-managed) temporary table
    /** Pre-created temporary tables (for example, an Oracle global temporary table managed by the schema) are
        never created or dropped with runtime DDL by SqlUtil

        @return @ref True "True" if this is a pre-created temporary table, @ref False "False" if not

        @since %SqlUtil 3.1
    */
    bool isPreCreatedTempTable() {
        return temp_precreated;
    }

    #! returns the temporary-table scope or @ref nothing "NOTHING" for a normal (non-temporary) table
    /** @return @ref SqlUtil::TT_Transaction, @ref SqlUtil::TT_Session, or @ref nothing "NOTHING" if this is not a
        temporary table

        @since %SqlUtil 3.1
    */
    *string getTempScope() {
        return temp_scope;
    }

    #! marks this table object as a temporary table with the given scope
    /** @param scope the temporary-table scope (@ref SqlUtil::TT_Transaction or @ref SqlUtil::TT_Session)
        @param precreated @ref True "True" if the temporary table is pre-created / schema-managed

        @note for internal use by @ref SqlUtil::AbstractDatabase::createTempTable(); does not issue any SQL

        @since %SqlUtil 3.1

        @throw PERMISSION-DENIED the calling code is restricted from database access and may not use the table's
        connection (see @ref sqlutil_sandbox_object_changes; since %SqlUtil 3.11.0)
    */
    setTempScope(string scope, bool precreated = False) {
        # it changes the object without the database (qore#8947)
        checkCallerMayChangeObject("setTempScope");
        temp_scope = scope;
        temp_precreated = precreated;
    }

    #! marks this table object as present (or not) in the database without issuing any SQL
    /** @note for internal use by @ref SqlUtil::AbstractDatabase::createTempTable() when registering a pre-created
        temporary table; does not issue any SQL

        @since %SqlUtil 3.1

        @throw PERMISSION-DENIED the calling code is restricted from database access and may not use the table's
        connection (see @ref sqlutil_sandbox_object_changes; since %SqlUtil 3.11.0)
    */
    setInDb(bool in_db = True) {
        # it changes the object without the database: an object that is not known to be in the database is changed
        # without it (see execSql()) (qore#8947)
        checkCallerMayChangeObject("setInDb");
        inDb = in_db;
        if (in_db) {
            manual = False;
        }
    }

    #! creates the table from a select statement and commits or rolls back the transaction
    /** @par Example:
        @code{.py}
target.createAsSelectCommit(source, {
    "columns": ("id", "name"),
    "where": {"type": "CUSTOMER"},
});
        @endcode

        @param source the source table for the select statement; this table must use the exact same datasource
        object as the current target table
        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument; for a recursive
        query, see @ref select_option_recursive_insert_create
        @param opt optional creation and data callback options; see
        @ref SqlUtil::AbstractTable::CreateAsSelectOptions for more info

        @return the return value from the underlying datasource execution call

        @throw OPTION-ERROR invalid or unsupported option
        @throw CREATE-TABLE-ERROR table has already been read from or created in the database
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR invalid select option or select statement
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive), or the
        database cannot run it in a create-as-select (see @ref select_option_recursive_insert_create)
        @throw VALUE-ERROR a value cannot be given in the SQL of a database that refuses bind values in a
        create-as-select (Oracle)

        @since SqlUtil 1.10
    */
    auto createAsSelectCommit(AbstractTable source, *hash<auto> select_hash, *hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        return createAsSelect(source, select_hash, opt);
    }

    #! creates the table from a select statement without transaction management
    /** @par Example:
        @code{.py}
target.createAsSelect(source, {"columns": ("id", "name")});
        @endcode

        @param source the source table for the select statement; this table must use the exact same datasource
        object as the current target table
        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument; for a recursive
        query, see @ref select_option_recursive_insert_create
        @param opt optional creation and data callback options; see
        @ref SqlUtil::AbstractTable::CreateAsSelectOptions for more info

        @return the return value from the underlying datasource execution call

        @throw OPTION-ERROR invalid or unsupported option
        @throw CREATE-TABLE-ERROR table has already been read from or created in the database
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR invalid select option or select statement
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive), or the
        database cannot run it in a create-as-select (see @ref select_option_recursive_insert_create)
        @throw VALUE-ERROR a value cannot be given in the SQL of a database that refuses bind values in a
        create-as-select (Oracle)

        @since SqlUtil 1.10
    */
    auto createAsSelect(AbstractTable source, *hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> info = getCreateAsSelectSqlWithInfo(source, select_hash, opt);
        on_success {
            inDb = True;
            manual = False;
        }
        return ds.vexec(info.sql, info.args);
    }

    #! creates the table from a select statement and returns execution metadata
    /** @par Example:
        @code{.py}
hash<SqlResultInfo> info = target.createAsSelectWithInfo(source, {"columns": ("id", "name")});
        @endcode

        @param source the source table for the select statement; this table must use the exact same datasource
        object as the current target table
        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument; for a recursive
        query, see @ref select_option_recursive_insert_create
        @param opt optional creation and data callback options; see
        @ref SqlUtil::AbstractTable::CreateAsSelectOptions for more info

        @return a hash giving the result of the operation, the SQL used for it, and bind arguments; the \c result key
        will hold the return value from the underlying datasource execution call

        @throw OPTION-ERROR invalid or unsupported option
        @throw CREATE-TABLE-ERROR table has already been read from or created in the database
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR invalid select option or select statement
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive), or the
        database cannot run it in a create-as-select (see @ref select_option_recursive_insert_create)
        @throw VALUE-ERROR a value cannot be given in the SQL of a database that refuses bind values in a
        create-as-select (Oracle)

        @since SqlUtil 1.10
    */
    hash<SqlResultInfo> createAsSelectWithInfo(AbstractTable source, *hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv = getCreateAsSelectSqlWithInfo(source, select_hash, opt);
        on_success {
            inDb = True;
            manual = False;
        }
        rv.result = ds.vexec(rv.sql, rv.args);
        return rv;
    }

    #! returns the SQL required to create the table from a select statement
    /** @par Example:
        @code{.py}
list<auto> args;
string sql = target.getCreateAsSelectSql(source, {"columns": ("id", "name")}, \args);
        @endcode

        @param source the source table for the select statement; it must use the exact same datasource object as the
        current target table
        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument; for a recursive
        query, see @ref select_option_recursive_insert_create
        @param args an optional reference to a list for any bind arguments
        @param opt optional creation and data callback options; see
        @ref SqlUtil::AbstractTable::CreateAsSelectOptions for more info

        @return the SQL string that can be used to create the target table from the source select statement

        @throw OPTION-ERROR invalid or unsupported option
        @throw CREATE-TABLE-ERROR table has already been read from or created in the database
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR invalid select option or select statement
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive), or the
        database cannot run it in a create-as-select (see @ref select_option_recursive_insert_create)
        @throw VALUE-ERROR a value cannot be given in the SQL of a database that refuses bind values in a
        create-as-select (Oracle)

        @since SqlUtil 1.10
    */
    string getCreateAsSelectSql(AbstractTable source, *hash<auto> select_hash, *reference<list<auto>> args,
            *hash<auto> opt) {
        return getCreateAsSelectSqlIntern(source, select_hash, \args, opt);
    }

    #! @ref SqlUtil::AbstractTable::getCreateAsSelectSql() variant
    string getCreateAsSelectSql(AbstractTable source, *hash<auto> select_hash, *reference<list<auto>> args) {
        return getCreateAsSelectSqlIntern(source, select_hash, \args, NOTHING);
    }

    #! @ref SqlUtil::AbstractTable::getCreateAsSelectSql() variant
    string getCreateAsSelectSql(AbstractTable source, *hash<auto> select_hash, *hash<auto> opt) {
        list<auto> args;
        return getCreateAsSelectSqlIntern(source, select_hash, \args, opt);
    }

    #! returns the SQL and bind arguments required to create the table from a select statement
    /** @par Example:
        @code{.py}
hash<SqlResultInfo> info = target.getCreateAsSelectSqlWithInfo(source, {"columns": ("id", "name")});
        @endcode

        @param source the source table for the select statement; it must use the exact same datasource object as the
        current target table
        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument; for a recursive
        query, see @ref select_option_recursive_insert_create
        @param opt optional creation and data callback options; see
        @ref SqlUtil::AbstractTable::CreateAsSelectOptions for more info

        @return a hash giving the SQL used for the operation and bind arguments

        @throw OPTION-ERROR invalid or unsupported option
        @throw CREATE-TABLE-ERROR table has already been read from or created in the database
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR invalid select option or select statement
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive), or the
        database cannot run it in a create-as-select (see @ref select_option_recursive_insert_create)
        @throw VALUE-ERROR a value cannot be given in the SQL of a database that refuses bind values in a
        create-as-select (Oracle)

        @since SqlUtil 1.10
    */
    hash<SqlResultInfo> getCreateAsSelectSqlWithInfo(AbstractTable source, *hash<auto> select_hash,
            *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.sql = getCreateAsSelectSqlIntern(source, select_hash, \rv.args, opt);
        return rv;
    }

    #! renames the table
    /** if the table is already known to be in the database in the database, then the changes are effected in the
        database also immediately; otherwise it is only updated internally

        @par Example:
        @code{.py}
table.rename("new_name");
        @endcode

        @param new_name the new name for the table
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if
        the table is already in the database)
        @param table_cache an optional @ref SqlUtil::Tables "Tables" argument to update the table name in any table
        cache

        @see getRenameSql()

        @throw PERMISSION-DENIED the calling code is restricted from database access and may not use the table's
        connection (see @ref sqlutil_sandbox_object_changes; since %SqlUtil 3.11.0)
    */
    rename(string new_name, *reference<string> sql, *Tables table_cache) {
        # the object is renamed without the database when it is not known to be in it (see execSql()), so it would
        # name another table for all code that holds it (qore#8947)
        checkCallerMayChangeObject("rename");
        # the table cache is changed after the database: it is checked first, so that a refusal changes nothing
        if (table_cache) {
            table_cache.checkCallerMayRename(name);
        }
        # issue #3352: do not execute runtime SQL while holding the lock
        {
            l.lock();
            on_exit l.unlock();

            sql = getRenameSqlImpl(new_name);
        }

        execSql(sql);
        doRenameIntern(new_name, table_cache);
    }

    #! Hook called whenever AbstractTable changes its table name (rename / align rename / rollback of rename)
    private onTableRenamed(string new_name) {
        name = new_name;
    }

    #! Captures table name state before an in-memory rename so doRenameIntern() can restore it on error (qore#10432)
    private hash<auto> saveTableNameState() {
        return {"name": name};
    }

    #! Restores table name state captured by saveTableNameState() if a rename fails (qore#10432)
    private restoreTableNameState(hash<auto> state) {
        name = state.name;
    }

    # renames the object without the database; private:internal: it is not part of the drivers' contract, and a subclass
    # that code declared itself (also code without a sandbox that may not access a database) does not call it on an
    # object that it was lent (qore#8947)
    private:internal doRenameIntern(string new_name, *Tables table_cache) {
        if (!table_cache) {
            onTableRenamed(new_name);
            return;
        }
        # the object is renamed before the cache, so that the cache gives the foreign constraints that reference the
        # table its new name and its new SQL name; the old name is restored if the cache refuses the rename
        string old_name = name;
        string old_sql_name = getSqlName();
        hash<auto> old_state = saveTableNameState();
        onTableRenamed(new_name);
        on_error restoreTableNameState(old_state);
        table_cache.tableRenamed(old_name, new_name, old_sql_name);
    }

    #! returns @ref True "True" if the table has no data rows, @ref False "False" if not
    /** @par Example:
        @code{.py}
bool b = table.emptyData();
        @endcode

        @return @ref True "True" if the table has no data rows, @ref False "False" if not

        @see
        - empty()
        - rowCount()
    */
    bool emptyData() {
        return findSingle() ? False : True;
    }

    #! returns @ref True "True" if the table has no definitions, @ref False "False" if not
    /** @par Example:
        @code{.py}
bool b = table.empty();
        @endcode

        @return @ref True "True" if the table has no definitions, @ref False "False" if not

        @see emptyData()
    */
    bool empty() {
        l.lock();
        on_exit l.unlock();
        return emptyUnlocked();
    }

    private bool emptyUnlocked() {
        if (!columns.empty()
            || !primaryKey.empty()
            || !indexes.empty()
            || !foreignConstraints.empty()
            || !constraints.empty()
            || !triggers.empty()
            || partitionStrategy
            || !partitions.empty())
            return False;

        return emptyImpl();
    }

    #! creates the object from a table description hash
    /** Primary-key and foreign-constraint metadata is validated without generating SQL to add the key or the
        constraint to an existing table. This also permits descriptions of keys and foreign constraints on databases
        that do not support adding them with \c ALTER \c TABLE, such as SQLite.

        @par Example:
        @code{.py}
hash<auto> description = source_table.getDescriptionHash();
AbstractTable target = AbstractTable::getTable(source_table.getDatasource(), source_table.getName());
target.setupTable(description);
list<auto> changes = source_table.getAlignSql(target);
        @endcode

        @param desc a @ref table_desc_hash "table description hash" describing the table
        @param opt an optional hash of options for the table creation string; see
        @ref SqlUtil::AbstractTable::TableOptions for common options; each driver can support additional
        driver-specific options

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw DESCRIPTION-ERROR invalid or unsupported description hash value passed
    */
    setupTable(hash<auto> desc, *hash<auto> opt) {
        # the method takes SQL text from the caller (a table description: native column types and default values, the
        # source of triggers and check constraints, index expressions and partition bounds), which runs on the
        # connection: code restricted from database access calls it only on an object that it created, as for
        # tryExecRaw(); the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # the SQL source of a description of code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            *string what = sqlutil_description_sql_text(desc);
            if (what) {
                sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(), what);
            }
        }
        setupTableIntern(desc, opt);
    }

    #! setupTable() for a description that the library wrote itself, whose SQL fragments are not the caller's (qore#9135)
    /** The object must be one that the library created for the call and that no other code holds yet; private:internal,
        so that a subclass cannot take its own description as the library's
    */
    private:internal setupLibraryTableIntern(hash<auto> desc, *hash<auto> opt) {
        library_description = True;
        on_exit library_description = False;
        setupTableIntern(desc, opt);
    }

    #! setupTable() without the check of the caller, for the library's own tables (qore#8977)
    private:internal setupTableIntern(hash<auto> desc, *hash<auto> opt) {
        # check description
        validateOptionsIntern("DESCRIPTION-ERROR", getTableDescriptionHashOptions(), \desc);

        if (desc.hasKey("check_constraints") && !supportsCheckDescriptionsImpl()) {
            throw "DESCRIPTION-ERROR", sprintf("%s: check_constraints is not supported by the %y driver",
                getDesc(), ds.getDriverName());
        }

        # check options
        hash copt = getColumnOptions();
        hash tcopt = getTableCreationOptions() + copt;
        opt = opt{tcopt.keys()};
        validateOptionsIntern("OPTION-ERROR", tcopt, \opt);

        # setup table cache
        if (!opt.table_cache)
            opt.table_cache = new Tables();

        l.lock();
        on_exit l.unlock();

        if (!emptyUnlocked()) {
            throw "DESCRIPTION-ERROR", sprintf("%s: cannot set up a non-empty table from a hash description",
                getDesc());
        }

        # add current table to cache
        opt.table_cache.addTemplate(name, self);

        list<string> drv = getDriverOptionKeys();

        # extract column options
        *hash<auto> oc = opt.(copt.keys());

        # process descriptions
        /* issue #1684: sqlutil: schema alignment skips column with name "driver"
            handle driver options with special logic: try to remove any driver
            configurations so that a column with the name "driver" can be
            supported
        */
        # a caller's column hash may be narrowed (e.g. to hash<string, hash<GenericColumnInfo>> when every column is
        # a GenericColumnInfo hash, as in a description from getDescriptionHash()), and storing a column description
        # with its driver options applied would throw, so the columns are processed in a copy that takes any value
        *hash<auto!> columns = desc.columns;
        if (columns.driver) {
            *hash<auto> h = remove columns.driver{SqlUtilDrivers + drv};
            if (h) {
                # if we have driver-specific info, add it to the columns hash
                foreach string key in (drv) {
                    if (h{key}) {
                        columns += h{key};
                    }
                }
                # if there is no column information, then delete the "driver" key
                if (!columns.driver)
                    delete columns.driver;
            }
        }

        # Oracle reports the index backing a primary key separately. Other databases create the index with
        # the key and can reject a second object with the same name. Keep an independent index intact.
        *string pk_index = desc.primary_key.driver.oracle.index;
        if (pk_index && !inlist("oracle", drv) && pk_index == desc.primary_key.name
                && desc.indexes{pk_index}.unique && desc.indexes{pk_index}.columns == desc.primary_key.columns) {
            remove desc.indexes{pk_index};
        }
        AbstractDatabase::checkDriverOptions(\desc.indexes, drv);
        AbstractDatabase::checkDriverOptions(\desc.primary_key, drv);
        AbstractDatabase::checkDriverOptions(\desc.unique_constraints, drv);
        AbstractDatabase::checkDriverOptions(\desc.foreign_constraints, drv);
        AbstractDatabase::checkDriverOptions(\desc.triggers, drv);
        # A partition strategy's driver hash can hold either normal multi-driver description overrides or
        # structural driver configuration returned by introspection.  Apply an override only when the active
        # datasource driver is explicitly present and the selected hash contains standard strategy keys;
        # otherwise preserve the structural configuration.
        *hash<auto> strategy_driver;
        if (desc.partition_strategy && desc.partition_strategy.driver) {
            foreach string key in (drv) {
                if (desc.partition_strategy.driver{key}) {
                    strategy_driver += desc.partition_strategy.driver{key};
                }
            }
        }
        if (strategy_driver && (exists strategy_driver.method || exists strategy_driver.columns
                || exists strategy_driver.auto || exists strategy_driver.driver)) {
            *hash<auto> structural_driver = strategy_driver.driver;
            # a caller's literal strategy may be narrowed (e.g. hash<string, hash<string, hash<string, string>>>
            # when it has only a "driver" key), and adding the "method" key to it would throw
            hash<auto!> strategy = desc.partition_strategy;
            strategy += strategy_driver - "driver";
            delete strategy.driver;
            if (structural_driver) {
                strategy.driver = structural_driver;
            }
            desc.partition_strategy = strategy;
        }

        # process column definitions
        foreach string cn in (columns.keyIterator()) {
            if (columns{cn}.typeCode() != NT_HASH)
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to column key %s is not a hash, got type %y "
                    "instead (%s)", getDesc(), DataProvider::AbstractDataProvider::getErrorName(cn), columns{cn}.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(columns{cn}));
            AbstractDatabase::checkDriverOptions(\columns{cn}, drv);
        }
        desc.columns = columns;

        # a caller's literal partition hash may be narrowed (e.g. when every partition has only a "driver" key),
        # and storing a partition with its driver options applied would throw
        if (desc.partitions) {
            hash<auto!> partitions = desc.partitions;
            foreach string pn in (partitions.keyIterator()) {
                if (partitions{pn}.typeCode() == NT_HASH) {
                    hash<auto> part = partitions{pn};
                    AbstractDatabase::checkDriverOptions(\part, drv);
                    partitions{pn} = part;
                }
            }
            desc.partitions = partitions;
        }

        preSetupTableImpl(\desc, opt);

        # add columns to table
        foreach string cn in (desc.columns.keyIterator()) {
            hash<auto> ch = desc.columns{cn};
            softbool nullable = !exists ch.notnull ? True : !(remove ch.notnull);
            # bug #1688: sqlutil: oracle: character_semantics can be
            # different for each column. So the global options (oc)
            # are overwriten with column options (ch).
            addColumnUnlocked(cn, oc + ch, nullable ? True : False);
        }

        # The effective strategy must be available while constructing driver-specific indexes and constraints.
        # Unique-key validation is deferred until all such objects have been added below.
        if (desc.partition_strategy) {
            setupPartitionStrategyUnlocked(desc.partition_strategy);
        }

        # add indexes to table
        foreach string ixn in (desc.indexes.keyIterator()) {
            if (desc.indexes{ixn}.typeCode() != NT_HASH)
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to index key %s is not a hash, got type %y "
                    "instead (%s)", getDesc(), DataProvider::AbstractDataProvider::getErrorName(ixn),
                    desc.indexes{ixn}.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(desc.indexes{ixn}));

            hash<auto> ih = desc.indexes{ixn};

            # apply per-index driver-specific overrides (e.g. {driver: {pgsql: {method: ivfflat}}})
            AbstractDatabase::checkDriverOptions(\ih, drv);

            if (!ih.columns || !inlist(ih.columns.typeCode(), (NT_LIST, NT_STRING)))
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to \"columns\" key for index %s is not a list "
                    "or a string, got type %y instead (%s)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(ixn), ih.columns.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(ih.columns));

            # build the per-index option hash: take the global index options from opt, plus any
            # index-specific keys from ih (e.g. method, with, opclass, index_tablespace); the "unique"
            # and "columns" keys are consumed positionally and must not appear as options
            hash<auto> ix_opt = opt.(getIndexOptions().keys()) + (ih - ("unique", "columns"));
            addIndexUnlocked(ixn, ih.unique ? True : False, ih.columns, ix_opt);
        }

        # add primary key to table
        if (desc.primary_key) {
            if (desc.primary_key.typeCode() != NT_HASH)
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to primary_key is not a hash, got type %y "
                    "instead (%y)", getDesc(), desc.primary_key.type(), desc.primary_key);
            if (!desc.primary_key.name || desc.primary_key.name.typeCode() != NT_STRING)
                throw "DESCRIPTION-ERROR", sprintf("%s: missing string value for 'name' key in primary_key hash: %s",
                    getDesc(), DataProvider::AbstractDataProvider::getErrorValue(desc.primary_key));

            hash<auto> pk_opt = opt.(getConstraintOptions().keys())
                + (desc.primary_key - ("name", "columns"));
            # A description constructs metadata only. Drivers such as SQLite can describe primary keys but
            # cannot add them to an existing table, so do not request ALTER TABLE SQL here.
            setPrimaryKeyUnlocked(addPrimaryKeyUnlockedIntern(desc.primary_key.name, desc.primary_key.columns,
                pk_opt, NOTHING, False));
        }

        # add unique constraints to table
        foreach string un in (desc.unique_constraints.keyIterator()) {
            if (desc.unique_constraints{un}.typeCode() != NT_HASH)
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to index key %s is not a hash, got type %y "
                    "instead (%s)", getDesc(), DataProvider::AbstractDataProvider::getErrorName(un),
                    desc.unique_constraints{un}.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(desc.unique_constraints{un}));

            hash<auto> ch = desc.unique_constraints{un};

            AbstractDatabase::checkDriverOptions(\ch, drv);

            if (!ch.columns || !inlist(ch.columns.typeCode(), (NT_LIST, NT_STRING)))
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to \"columns\" key for unique constraint %s "
                    "is not a list or a string, got type %y instead (%s)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(un),
                    ch.columns.type(), DataProvider::AbstractDataProvider::getErrorValue(ch.columns));

            if (constraints.hasKey(un))
                continue;
            hash<auto> uk_opt = opt.(getConstraintOptions().keys()) + (ch - "columns");
            # a description constructs metadata only: drivers such as SQLite cannot add a unique constraint to an
            # existing table with ALTER TABLE, so do not request the SQL that adds it here
            AbstractUniqueConstraint uk = addUniqueConstraintUnlockedIntern(un, ch.columns, uk_opt, NOTHING, False);
            if (!constraints) {
                constraints @= new Constraints();
            }
            constraints.add(un, uk);
        }

        if (partitionStrategy && partitionUniqueKeysRequireAllColumnsImpl()) {
            validatePartitionUniqueKeysUnlocked(getAllPartitionKeyColumnsUnlocked(partitionStrategy),
                "DESCRIPTION-ERROR");
        }

        # add foreign constraints to table
        foreach string cn in (desc.foreign_constraints.keyIterator()) {
            if (desc.foreign_constraints{cn}.typeCode() != NT_HASH)
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to foreign constraint key %s is not a hash, "
                    "got type %y instead (%s)", getDesc(), DataProvider::AbstractDataProvider::getErrorName(cn),
                    desc.foreign_constraints{cn}.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(desc.foreign_constraints{cn}));

            hash<auto> ch = desc.foreign_constraints{cn};

            if (!ch.columns || !inlist(ch.columns.typeCode(), (NT_LIST, NT_STRING)))
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to \"columns\" key for foreign constraint %s "
                    "is not a list or a string, got type %y instead (%s)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(cn),
                    ch.columns.type(), DataProvider::AbstractDataProvider::getErrorValue(ch.columns));

            if (!ch.table || ch.table.typeCode() != NT_STRING)
                throw "DESCRIPTION-ERROR", sprintf("%s: missing string value for \"table\" key in foreign constraint "
                    "%s description: %s", getDesc(), DataProvider::AbstractDataProvider::getErrorName(cn),
                    DataProvider::AbstractDataProvider::getErrorValue(ch));

            if (exists ch.target_columns && !inlist(ch.target_columns.typeCode(), (NT_LIST, NT_STRING)))
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to \"target_columns\" key for foreign "
                    "constraint %s is not a list or a string, got type %y instead (%s)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(cn), ch.target_columns.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(ch.target_columns));

            if (!ch.target_columns)
                ch.target_columns = ch.columns;

            try {
                hash<auto> fk_opt = opt.(getForeignConstraintOptions().keys())
                    + (ch - ("columns", "table", "target_columns"));
                # a description constructs metadata only: drivers such as SQLite cannot add a foreign constraint to
                # an existing table, so do not request ALTER TABLE SQL here
                # the constraint is recorded in the cached target table: checked before the target's description is
                # read (qore#8947), as in getAddForeignConstraintSql()
                checkCallerMayChangeCachedTarget(fk_opt.table_cache, ch.table, "setupTable", False);
                AbstractForeignConstraint fk = addForeignConstraintUnlockedIntern(cn, ch.columns, ch.table,
                    ch.target_columns, fk_opt, NOTHING, False);
                setForeignConstraintIntern(cn, fk, fk_opt.table_cache, "setupTable", False);
            } catch (hash<ExceptionInfo> ex) {
                rethrow ex.err, sprintf("error setting up %s: %s", getDesc(), ex.desc), ex.arg;
            }
        }

        if (desc.hasKey("check_constraints")) {
            has_check_description = True;
            foreach hash<auto> item in (desc.check_constraints.pairIterator()) {
                if (item.value.typeCode() != NT_STRING || !trim(item.value).val()) {
                    throw "DESCRIPTION-ERROR", sprintf("check constraint %s requires a nonempty SQL expression",
                        DataProvider::AbstractDataProvider::getErrorName(item.key));
                }
                checkUniqueConstraintName("DESCRIPTION-ERROR", item.key);
                if (!constraints) {
                    constraints @= new Constraints();
                }
                constraints.add(item.key, addCheckConstraintImpl(item.key, item.value, NOTHING));
            }
        }

        # add triggers to table
        foreach string tn in (desc.triggers.keyIterator()) {
            if (desc.triggers{tn}.typeCode() != NT_STRING)
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to trigger key %s is not a string giving the "
                    "trigger source code, got type %y instead (%s)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(tn),
                    desc.triggers{tn}.type(), DataProvider::AbstractDataProvider::getErrorValue(desc.triggers{tn}));
            string src = desc.triggers{tn};

            addTriggerUnlocked(tn, src, opt.(getTriggerOptions().keys()));
        }

        foreach string pn in (desc.partitions.keyIterator()) {
            if (desc.partitions{pn}.typeCode() != NT_HASH) {
                throw "DESCRIPTION-ERROR", sprintf("%s: value assigned to partition key %s is not a hash, got type "
                    "%y instead (%s)", getDesc(), DataProvider::AbstractDataProvider::getErrorName(pn),
                    desc.partitions{pn}.type(),
                    DataProvider::AbstractDataProvider::getErrorValue(desc.partitions{pn}));
            }

            hash<auto!> ps(desc.partitions{pn});
            if (!ps.name) {
                ps.name = pn;
            } else if (ps.name != pn) {
                throw "DESCRIPTION-ERROR", sprintf("%s: partition key %s has mismatched name %s", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(pn), getErrorNameValue(ps.name));
            }
            addPartitionToCacheUnlocked(normalizePartitionSpecUnlocked(ps, "DESCRIPTION-ERROR"));
        }

        # issue #1483: the comment of the table
        table_comment = desc.comment;
        table_comment_known = True;

        setupTableImpl(desc, opt);
    }

    #! adds a column to the table; if the table is already known to be in the database, then it is added in the database also immediately; otherwise it is only added internally and can be created when create() is called for example
    /** @par Example:
        @code{.py}
table.addColumn("name", ("qore_type": Type::String, "size": 50), False);
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param cname the name of the column
        @param opt a hash<auto> describing the column; the following keys are permitted (other column options may be supported depending on the underlying AbstractTable implementation):
        - \c qore_type: a qore type string that will be converted to a native DB type with some default conversion;
        - \c native_type: the native database column type; if both \c native_type and \c qore_type are given then \c native_type is used
        - \c size: for data types requiring a size component, the size; for numeric columns this represents the precision for example
        - \c scale: for numeric data types, this value gives the scale
        - \c default_value: the default value for the column
        - \c default_value_native: a boolean flag to say if a \c default_value should be validated against table column type (False) or used as it is (True) to allow to use DBMS native functions or features. Defaults to False. It is strongly recommended to use \c default_value_native for \c default_value in \c driver specific sub-hash to avoid non-portable schema hashes
        @param nullable if @ref True "True" then the column can hold NULL values; note that primary key columns cannot be nullable
        @param lsql an optional reference to a list of strings to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @throw COLUMN-ERROR no \c native_type or \c qore_type keys in column option hash, column already exists, invalid column data

        @note make sure and add a \c default_value value when adding a column with a \c "not null" constraint with existing data

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractColumn addColumn(string cname, hash<auto> opt, bool nullable = True, *reference lsql) {
        # the method takes SQL text from the caller (a native column type or a native default value), which runs on the
        # connection: code restricted from database access calls it only on an object that it created, as for
        # tryExecRaw(); the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();

        return getDescriptionForCaller(addColumnUnlocked(cname, opt, nullable, \lsql));
    }

    #! returns a list of SQL strings that can be use to add a column to the table
    /** @par Example:
        @code{.py}
list l = table.getAddColumnSql("name", ("qore_type": Type::String, "size": 50), False);
        @endcode

        @param cname the name of the column
        @param copt a hash<auto> describing the column; the following keys are permitted (other column options may be supported depending on the underlying AbstractTable implementation):
        - \c qore_type: a qore type string that will be converted to a native DB type with some default conversion;
        - \c native_type: the native database column type; if both \c native_type and \c qore_type are given then \c native_type is used
        - \c size: for data types requiring a size component, the size; for numeric columns this represents the precision for example
        - \c scale: for numeric data types, this value gives the scale
        - \c default_value: the default value for the column
        - \c default_value_native: a boolean flag to say if a \c default_value should be validated against table column type (False) or used as it is (True) to allow to use DBMS native functions or features. Defaults to False. It is strongly recommended to use \c default_value_native for \c default_value in \c driver specific sub-hash to avoid non-portable schema hashes
        @param nullable if @ref True "True" then the column can hold NULL values; note that primary key columns cannot be nullable
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return a list of SQL strings that can be use to add a column to the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw COLUMN-ERROR no \c native_type or \c qore_type keys in column option hash, column already exists, invalid column data

        @note
        - make sure and add a \c default_value value when adding a column with a \c "not null" constraint with existing data
        - if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @see inDb() for a method that tells if the table is already in the database or not

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    list<auto> getAddColumnSql(string cname, hash<auto> copt, bool nullable = True, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getAddColumnSql", True);
        }
        # the method takes SQL text from the caller (a native column type or a native default value), which runs on the
        # connection: code restricted from database access calls it only on an object that it created, as for
        # tryExecRaw(); the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        list lsql;

        {
            l.lock();
            on_exit l.unlock();
            addColumnUnlocked(cname, copt, nullable, \lsql, False, opt.sql_callback_executed);
        }

        return AbstractDatabase::doCallback(opt, lsql, AbstractDatabase::AC_Add, "column", name, cname);
    }

    #! Raises an error for a column name that is not valid in its encoding (qore#9006)
    /** Such a name is the name of no column: looking it up raises \c ENCODING-CONVERSION-ERROR for a UTF-16 string with
        a lone surrogate, and writing it into SQL raises \c INVALID-ENCODING for invalid UTF-8

        @param err the error code to raise
        @param cname the column name
        @param op the operation, written after the table's description in the error, if any (ex: \c "add index")
        @param obj_name the name of the object of the operation, written after it, if any; it is formatted only for
        the error
        @param what what the column is (ex: \c "target column")

        @throw err the column name is not valid in its encoding
    */
    private:internal checkColumnNameEncoding(string err, auto cname, *string op, *string obj_name, string what = "column") {
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(cname)) {
            throw err, sprintf("%s%s %s %s: the %s name is not valid in its encoding", getDesc(),
                op ? sprintf(" %s %s", op, DataProvider::AbstractDataProvider::getErrorName(obj_name)) : "", what,
                DataProvider::AbstractDataProvider::getErrorName(cname), what);
        }
    }

    #! Raises an error for the name of an object that is not valid in its encoding (qore#9006)
    /** Such a name cannot be looked up (a UTF-16 string with a lone surrogate raises \c ENCODING-CONVERSION-ERROR)
        nor written into SQL (invalid UTF-8 raises \c INVALID-ENCODING)

        @param err the error code to raise
        @param what what the name is (ex: \c "index")
        @param name the name

        @throw err the name is not valid in its encoding
    */
    private:internal checkObjectNameEncoding(string err, string what, string name) {
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(name)) {
            throw err, sprintf("%s: the %s name is not valid in its encoding", getDesc(), what);
        }
    }

    #! Returns a name for an error message (qore#9006)
    /** @param name the name; a string, or another value, such as no value for a partition without a name

        @return a string as @ref DataProvider::AbstractDataProvider::getErrorName() writes it, another value as
        @ref DataProvider::AbstractDataProvider::getErrorValue() writes it (ex: \c "null" for no value)
    */
    private:internal static string getErrorNameValue(auto name) {
        return name.typeCode() == NT_STRING
            ? DataProvider::AbstractDataProvider::getErrorName(name)
            : DataProvider::AbstractDataProvider::getErrorValue(name);
    }

    #! Returns @ref True if the value is, or a list holds, a string that is not valid in its encoding (qore#9006)
    /** Such a list cannot be compared with a list of another encoding: a UTF-16 string with a lone surrogate raises
        \c ENCODING-CONVERSION-ERROR
    */
    private:internal static bool hasEncodingInvalidString(auto value) {
        if (value.typeCode() == NT_LIST) {
            foreach auto v in (value) {
                if (DataProvider::AbstractDataProvider::isEncodingInvalid(v)) {
                    return True;
                }
            }
            return False;
        }
        return DataProvider::AbstractDataProvider::isEncodingInvalid(value);
    }

    private AbstractColumn addColumnUnlocked(string cname, hash<auto> opt, bool nullable = True, *reference lsql,
            bool do_exec = True, bool modify_table = True) {
        checkColumnNameEncoding("COLUMN-ERROR", cname);
        if (!columns)
            columns @= new Columns();
        else if (columns.hasKey(cname))
            throw "COLUMN-ERROR", sprintf("%s column %y: this column already exists", getDesc(), cname);

        if (!opt.native_type && !opt.qore_type)
            throw "COLUMN-ERROR", sprintf("%s column %y: no native_type or qore_type keys in column option hash: %s",
                getDesc(), cname, DataProvider::AbstractDataProvider::getErrorValue(opt));

        AbstractColumn c = makeColumn(cname, opt, nullable);

        # resolve catalog name if open before generating ALTER TABLE SQL (qore#10432)
        prepareCatalogName();

        # add column in table if the table is already known to be in the database
        lsql = c.getAddColumnSql(self);
        if (do_exec)
            execSql(lsql);

        # add the column to the internal column representation
        if (modify_table)
            addColumnToTableUnlocked(c);

        return c;
    }

    private addColumnToTableUnlocked(AbstractColumn c) {
        columns.add(c.name, c);
    }

    #! modifies an existing column in the table; if the table is already known to be in the database, then the changes are effected in the database also immediately; otherwise it is only updated internally and the new column definition will be created when create() is called for example
    /** @par Example:
        @code{.py}
table.modifyColumn("name", ("qore_type": Type::String, "size": 240), False);
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param cname the name of the column
        @param opt a hash<auto> describing the column; the following keys are permitted (other column options may be supported depending on the underlying AbstractTable implementation):
        - \c qore_type: a qore type string that will be converted to a native DB type with some default conversion;
        - \c native_type: the native database column type; if both \c native_type and \c qore_type are given then \c native_type is used
        - \c size: for data types requiring a size component, the size; for numeric columns this represents the precision for example
        - \c scale: for numeric data types, this value gives the scale
        - \c default_value: the default value for the column
        - \c default_value_native: a boolean flag to say if a \c default_value should be validated against table column type (False) or used as it is (True) to allow to use DBMS native functions or features. Defaults to False. It is strongly recommended to use \c default_value_native for \c default_value in \c driver specific sub-hash to avoid non-portable schema hashes
        @param lsql an optional reference to a list of strings to retrieve the SQL used to modify the table (only executed if the table is already in the database)
        @param alignment optional alignment options, including @c timestamp_source_zones
        @since SqlUtil 3.11.0 added the @a alignment argument

        @param nullable if @ref True "True" then the column can hold NULL values; note that primary key columns cannot be nullable

        @throw COLUMN-ERROR no \c native_type or \c qore_type keys in column option hash, column does not exist, invalid column data

        @note make sure and add a \c default_value value when modifying a column to have a \c "not null" constraint with existing data

        @see inDb() for a method that tells if the table is already in the database or not
        @throw TIMESTAMP-ZONE-ALIGNMENT-ERROR populated timestamp conversion without a valid explicit zone
        @throw TIMESTAMP-ZONE-ALIGNMENT-NOT-SUPPORTED a zone conversion requires a manual migration
        @throw TIMESTAMP-ZONE-ALIGNMENT-RECOVERY an unfinished Oracle redefinition requires inspection
    */
    AbstractColumn modifyColumn(string cname, hash<auto> opt, bool nullable = True, *reference lsql,
            *hash<auto> alignment) {
        # the method takes SQL text from the caller (a native column type or a native default value), which runs on the
        # connection: code restricted from database access calls it only on an object that it created, as for
        # tryExecRaw(); the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \alignment);
        l.lock();
        on_exit l.unlock();
        getColumnsUnlocked();
        checkColumnNameEncoding("COLUMN-ERROR", cname);
        if (!columns.hasKey(cname))
            throw "COLUMN-ERROR", sprintf("%s column %y: the given column does not exist", getDesc(), cname);

        if (!opt.native_type && !opt.qore_type)
            throw "COLUMN-ERROR", sprintf("%s column %y: no native_type or qore_type keys in column option hash: %s", getDesc(), cname,
                DataProvider::AbstractDataProvider::getErrorValue(opt));

        AbstractColumn c = makeColumn(cname, opt, nullable);

        # add column in table if the table already exists in the DB
        execSql(lsql = columns{cname}.getModifySql(self, c, alignment));

        # replaces the column in the internal column representation with the new definition
        addColumnToTableUnlocked(c);
        return getDescriptionForCaller(c);
    }

    #! gets a list of SQL strings that can be used to modify an existing column in the table
    /** @par Example:
        @code{.py}
list l = table.getModifyColumnSql("name", ("qore_type": Type::String, "size": 240), False);
        @endcode

        @param cname the name of the column
        @param copt a hash<auto> describing the column; the following keys are permitted (other column options may be supported depending on the underlying AbstractTable implementation):
        - \c qore_type: a qore type string that will be converted to a native DB type with some default conversion;
        - \c native_type: the native database column type; if both \c native_type and \c qore_type are given then \c native_type is used
        - \c size: for data types requiring a size component, the size; for numeric columns this represents the precision for example
        - \c scale: for numeric data types, this value gives the scale
        - \c default_value: the default value for the column
        - \c default_value_native: a boolean flag to say if a \c default_value should be validated against table column type (False) or used as it is (True) to allow to use DBMS native functions or features. Defaults to False. It is strongly recommended to use \c default_value_native for \c default_value in \c driver specific sub-hash to avoid non-portable schema hashes
        @param nullable if @ref True "True" then the column can hold NULL values; note that primary key columns cannot be nullable
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return a list of SQL strings that can be used to modify an existing column in the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw COLUMN-ERROR no \c native_type or \c qore_type keys in column option hash, column does not exist, invalid column data

        @note
        - make sure and add a \c default_value value when modifying a column to have a \c "not null" constraint with existing data
        - if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @see inDb() for a method that tells if the table is already in the database or not
        @throw TIMESTAMP-ZONE-ALIGNMENT-ERROR populated timestamp conversion without a valid explicit zone
        @throw TIMESTAMP-ZONE-ALIGNMENT-NOT-SUPPORTED a zone conversion requires a manual migration
        @throw TIMESTAMP-ZONE-ALIGNMENT-RECOVERY an unfinished Oracle redefinition requires inspection

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    list<auto> getModifyColumnSql(string cname, hash<auto> copt, bool nullable = True, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getModifyColumnSql", True);
        }
        # the method takes SQL text from the caller (a native column type or a native default value), which runs on the
        # connection: code restricted from database access calls it only on an object that it created, as for
        # tryExecRaw(); the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();
        getColumnsUnlocked();
        checkColumnNameEncoding("COLUMN-ERROR", cname);
        if (!columns.hasKey(cname))
            throw "COLUMN-ERROR", sprintf("%s column %y: the given column does not exist", getDesc(), cname);

        if (!copt.native_type && !copt.qore_type)
            throw "COLUMN-ERROR", sprintf("%s column %y: no native_type or qore_type keys in column option hash: %s", getDesc(), cname,
                DataProvider::AbstractDataProvider::getErrorValue(copt));

        AbstractColumn c = makeColumn(cname, copt, nullable);
        # replaces the column in the internal column representation with the new definition
        on_success if (opt.sql_callback_executed)
            addColumnToTableUnlocked(c);

        return AbstractDatabase::doCallback(opt, columns{cname}.getModifySql(self, c, opt), AbstractDatabase::AC_Modify, "column", cname, name, NOTHING, c.getNativeTypeString());
    }

    #! renames an existing column; if the table is already known to be in the database, then the changes are effected in the database also immediately; otherwise it is only updated internally
    /** @par Example:
        @code{.py}
AbstractColumn col = table.renameColumn("name", "family_name");
        @endcode

        @param old_name the current name of the column
        @param new_name the new name of the column
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return the column object that was updated

        @throw COLUMN-ERROR if the given column does not exist in the table

        @see modifyColumn() for a method that allows the column definition to be updated

        @note if any primary key or foreign table constraints refer to the column, the internal representations are also renamed, however check constraints are not updated and will be invalid if they refer to the renamed column
    */
    AbstractColumn renameColumn(string old_name, string new_name, *reference<string> sql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();
        getColumnsUnlocked();
        checkColumnNameEncoding("COLUMN-ERROR", old_name);
        checkColumnNameEncoding("COLUMN-ERROR", new_name);
        if (!columns.hasKey(old_name))
            throw "COLUMN-ERROR", sprintf("%s column %y: the given column does not exist", getDesc(), old_name);

        AbstractColumn c = columns{old_name};

        # add column in table if the table already exists in the DB
        execSql(sql = c.getRenameSql(self, new_name));

        renameColumnIntern(c, new_name);

        return getDescriptionForCaller(c);
    }

    #! gets an SQL string that can be used to rename an existing column in the table
    /** @par Example:
        @code{.py}
string sql = table.getRenameColumnSql("name", "family_name");
        @endcode

        @param old_name the current name of the column
        @param new_name the new name of the column
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return an SQL string that can be used to rename an existing column in the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw COLUMN-ERROR if the old column does not exist in the table or the new column already does

        @see getModifyColumnSql() for a method that allows the column definition to be updated

        @note if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    string getRenameColumnSql(string old_name, string new_name, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getRenameColumnSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();
        getColumnsUnlocked();
        checkColumnNameEncoding("COLUMN-ERROR", old_name);
        checkColumnNameEncoding("COLUMN-ERROR", new_name);

        if (!columns.hasKey(old_name))
            throw "COLUMN-ERROR", sprintf("rename %s column %y to %y: old column %y column does not exist", getDesc(), old_name, new_name, old_name);

        if (columns.hasKey(new_name))
            throw "COLUMN-ERROR", sprintf("rename %s column %y to %y: new column %y already exists in the table", getDesc(), old_name, new_name, new_name);

        on_success if (opt.sql_callback_executed)
            renameColumnIntern(columns{old_name}, new_name);

        return AbstractDatabase::doCallback(opt, columns{old_name}.getRenameSql(self, new_name), AbstractDatabase::AC_Rename, "column", old_name, name, new_name);
    }

    private AbstractColumn renameColumnIntern(AbstractColumn c, string new_name) {
        string old_name = c.name;

        # rename column after database is updated
        c.setDdlName(new_name);

        # replaces the column in the internal column representation with the new definition
        columns.renameKey(old_name, new_name);

        # now rename column in any constraints
        # check primary key
        if (!primaryKey.empty() && primaryKey.hasKey(old_name))
            primaryKey.renameKey(old_name, new_name);

        # check foreign constraints
        foreach AbstractForeignConstraint fk in (foreignConstraints.iterator()) {
            if (fk.hasKey(old_name))
                fk.renameKey(old_name, new_name);
        }

        # check unique constraints
        foreach AbstractConstraint ac in (constraints.iterator()) {
            if (!(ac instanceof AbstractUniqueConstraint))
                continue;
            AbstractUniqueConstraint uc = cast<AbstractUniqueConstraint>(ac);
            if (uc.hasKey(old_name))
                uc.renameKey(old_name, new_name);
        }

        # FIXME: check constraints are not updated

        return c;
    }

    private validateOptionsIntern(string err, hash<auto> ropt, reference<hash<auto>> opt) {
        # the table name, which the base writes with "%s": a name that is not valid in its encoding is described
        # (qore#9006)
        AbstractSqlUtilBase::validateOptionsIntern(err, ropt, \opt,
            DataProvider::AbstractDataProvider::isEncodingInvalid(name)
                ? DataProvider::AbstractDataProvider::getErrorName(name)
                : name);
    }

    private validateOptionsIntern(string err, hash<auto> ropt, reference<hash<auto>> opt, string tag) {
        AbstractSqlUtilBase::validateOptionsIntern(err, ropt, \opt, tag);
    }

    private execSql(softlist lsql) {
        #map printf("%s;\n", $1), lsql;
        if (inDb) {
            on_success ds.commit();
            on_error ds.rollback();
            map ds.execRaw($1), lsql;
        }
        else
            manual = True;
    }

    #! adds a primary key to the table; if the table is already known to be in the database, then it is added in the database also immediately; otherwise it is only added internally and can be created when create() is called for example
    /** @par Example:
        @code{.py}
string sql;
AbstractPrimaryKey pk = table.addPrimaryKey("pk_mytable", "id", ("index_tablespace": "index1"), \sql);
printf("%s;\n", sql);
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param pkname the name of the new primary key constraint
        @param cols a single column name or a list of columns that make up the primary key
        @param opt a hash of options for the new primary key; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::ConstraintOptions
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database); the reference is set to an empty string for a table that is not in the database if the database cannot add a primary key to an existing table (ex: SQLite), as the key is then created with the table by create()

        @return an AbstractPrimaryKey object corresponding to the primary key created

        @throw PRIMARY-KEY-ERROR the table already has a primary key or invalid columns or options passed, or the
        name or a column name is not valid in its encoding

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractPrimaryKey addPrimaryKey(string pkname, softlist cols, *hash<auto> opt, *reference<string> sql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();

        return getDescriptionForCaller(addPrimaryKeyUnlocked(pkname, cols, opt, \sql));
    }

    #! returns the SQL that can be used to add a primary key to the table
    /** @par Example:
        @code{.py}
string sql = table.getAddPrimaryKeySql("pk_mytable", "id", ("index_tablespace": "index1"), opt);
printf("%s;\n", sql);
        @endcode

        @param pkname the name of the new primary key constraint
        @param cols a single column name or a list of columns that make up the primary key
        @param pkopt a hash of options for the new primary key; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::ConstraintOptions
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return the SQL that can be used to add a primary key to the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw PRIMARY-KEY-ERROR the table already has a primary key or invalid columns or options passed, or the
        name or a column name is not valid in its encoding

        @see inDb() for a method that tells if the table is already in the database or not

        @note if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    string getAddPrimaryKeySql(string pkname, softlist cols, *hash pkopt, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getAddPrimaryKeySql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);
        l.lock();
        on_exit l.unlock();

        string sql;
        AbstractPrimaryKey pk = addPrimaryKeyUnlockedIntern(pkname, cols, pkopt, \sql);
        on_success if (opt.sql_callback_executed) {
            setPrimaryKeyUnlocked(pk);
            manual = True;
        }
        return AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Add, "primary key", pkname, getSqlName());
    }

    private setPrimaryKeyUnlocked(AbstractPrimaryKey pk) {
        primaryKey @= pk;
    }

    private AbstractPrimaryKey addPrimaryKeyUnlocked(string pkname, softlist cols, *hash<auto> opt, *reference<string> sql) {
        # a table that is not in the database gets the key with create(): the SQL to add it to an existing table is
        # only given, not executed, so it is not written for a database that cannot add one, and the caller's
        # variable gets an empty string, not the SQL of an earlier call (qore#9421)
        bool generate_sql = inDb || canAddPrimaryKeyToExistingTableImpl();
        AbstractPrimaryKey pk = addPrimaryKeyUnlockedIntern(pkname, cols, opt, \sql, generate_sql);
        if (!generate_sql) {
            sql = "";
        }
        execSql(sql);
        setPrimaryKeyUnlocked(pk);
        return pk;
    }

    private AbstractPrimaryKey addPrimaryKeyUnlockedIntern(string pkname, softlist cols, *hash<auto> opt,
            *reference<string> sql, bool generate_sql = True) {
        checkObjectNameEncoding("PRIMARY-KEY-ERROR", "primary key", pkname);
        getColumnsUnlocked();
        if (!manual)
            getIndexesUnlocked();

        # load constraints if needed, verify unique constraint name, validate/process options
        checkUniqueConstraintNameValidateOptions("PRIMARY-KEY-ERROR", pkname, getConstraintOptions(), \opt);

        if (!primaryKey.empty())
            throw "PRIMARY-KEY-ERROR", sprintf("%s add primary key %s: already has primary key %s with columns: %y",
                getDesc(), DataProvider::AbstractDataProvider::getErrorName(pkname),
                DataProvider::AbstractDataProvider::getErrorName(primaryKey.getName()), primaryKey.keys());

        if (!cols)
            throw "PRIMARY-KEY-ERROR", sprintf("%s add primary key %s: no column names passed to %s::addPrimaryKey()",
                getDesc(), DataProvider::AbstractDataProvider::getErrorName(pkname), self.className());

        hash<auto> ch;
        while (cols) {
            auto v = shift cols;
            if (v.typeCode() != NT_STRING)
                throw "PRIMARY-KEY-ERROR", sprintf("%s add primary key %s: %y argument passed as column name to "
                    "%s::addPrimaryKey(); expecting \"string\" (value: %s)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(pkname), v.type(), self.className(),
                    DataProvider::AbstractDataProvider::getErrorValue(v));
            checkColumnNameEncoding("PRIMARY-KEY-ERROR", v, "add primary key", pkname);
            if (!columns.hasKey(v))
                throw "PRIMARY-KEY-ERROR", sprintf("%s add primary key %s: table has no column named %y", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(pkname), v);
            ch{v} = columns{v};
        }

        preparePartitionAlignedOptionsUnlocked("CONSTRAINT-OPTION-ERROR", "primary key", pkname, True, ch, \opt);

        # get the new primary key object
        AbstractPrimaryKey pk = addPrimaryKeyImpl(pkname, ch, opt);

        # find matching index for unique constraint
        pk.findMatchingIndex(indexes);

        if (generate_sql) {
            if (opt.partition_aligned) {
                prepareCreateSqlOptionsImpl(\opt);
            }
            sql = pk.getCreateSql(getSqlName(), opt);
        }

        return pk;
    }

    #! gets a list of SQL strings to drop all constraints and indexes with the given column name; if the column does not exist then an empty list is returned
    /** @par Example:
        @code{.py}
list l = table.getDropAllConstraintsAndIndexesOnColumnSql("status");
        @endcode

        @param cname the name of the column
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @throw OPTION-ERROR invalid or unsupported option passed

        @note
        - this method retrieves current primary key definition from the database if not already loaded or defined
        - if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @see inDb() for a method that tells if the table is already in the database or not

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    list<auto> getDropAllConstraintsAndIndexesOnColumnSql(string cname, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getDropAllConstraintsAndIndexesOnColumnSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        return getDropAllConstraintsAndIndexesOnColumnSqlUnlocked(cname, opt);
    }

    private list<auto> getDropAllConstraintsAndIndexesOnColumnSqlUnlocked(string cname, *hash<auto> opt) {
        getAllConstraintsUnlocked();
        getIndexesUnlocked();

        list lst = ();

        if (primaryKey && primaryKey.hasColumn(cname)) {
            on_success if (opt.sql_callback_executed)
                remove primaryKey;

            # in a schema alignment, the foreign constraints that reference the key are dropped first
            lst += getDropReferencingForeignConstraintsSqlUnlocked(primaryKey.keys(), opt);
            lst += AbstractDatabase::doCallback(opt, primaryKey.getDropSql(getSqlName()), AbstractDatabase::AC_Drop, "primary key", primaryKey.getName(), getSqlName());
        }

        foreach AbstractConstraint c in (constraints.iterator()) {
            if (c.hasColumn(cname)) {
                if (c instanceof AbstractUniqueConstraint) {
                    lst += getDropReferencingForeignConstraintsSqlUnlocked(cast<AbstractUniqueConstraint>(c).keys(),
                        opt);
                }
                on_success if (opt.sql_callback_executed) {
                    constraints.take(c.getName());
                    # if it's a unique constraint, remove any index with the same name if it exists
                    # in the index container (the backing index is not always stored separately; ex:
                    # on PostgreSQL indexes backing unique constraints are not kept in the container)
                    if (c instanceof AbstractUniqueConstraint && constraintsLinkedToIndexesImpl()
                        && indexes.hasKey(c.getName()))
                        indexes.take(c.getName());
                }

                lst += AbstractDatabase::doCallback(opt, c.getDropSql(getSqlName()), AbstractDatabase::AC_Drop, "constraint", c.getName(), getSqlName());
            }
        }

        foreach AbstractForeignConstraint fk in (foreignConstraints.iterator()) {
            if (fk.hasColumn(cname)) {
                on_success if (opt.sql_callback_executed)
                    foreignConstraints.take(fk.getName());

                lst += AbstractDatabase::doCallback(opt, fk.getDropSql(getSqlName()), AbstractDatabase::AC_Drop,
                    "foreign constraint", fk.getName(), getSqlName());
            }
        }

        foreach AbstractIndex ix in (indexes.iterator()) {
            if (ix.hasColumn(cname)) {
                on_success if (opt.sql_callback_executed)
                    indexes.take(ix.name);

                lst += getDropReferencingForeignConstraintsSqlUnlocked(ix.columns.keys(), opt);
                lst += AbstractDatabase::doCallback(opt, ix.getDropSql(getSqlName()), AbstractDatabase::AC_Drop, "index", ix.name, getSqlName());
            }
        }

        return lst;
    }

    #! gets a list of SQL strings that can be used to drop the primary key from the table
    /** @par Example:
        @code{.py}
list l = table.getDropPrimaryKeySql();
        @endcode

        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return a list of SQL strings that can be used to drop the primary key from the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw PRIMARY-KEY-ERROR the table has no primary key

        @note
        - this method retrieves current primary key definition from the database if not already loaded or defined
        - if there are known foreign contraints on the primary key, SQL for dropping those constraints is also returned
        - if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @see inDb() for a method that tells if the table is already in the database or not

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    list<auto> getDropPrimaryKeySql(*hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getDropPrimaryKeySql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        getPrimaryKeyUnlocked();
        if (primaryKey.empty())
            throw "PRIMARY-KEY-ERROR", sprintf("%s: has no primary key", getDesc());

        on_success if (opt.sql_callback_executed)
            remove primaryKey;

        list l = ();
        map l += AbstractDatabase::doCallback(opt, $1.fk.getDropSql($1.table), AbstractDatabase::AC_Drop, "foreign constraint", $1.fk.getName(), $1.table), primaryKey.getSourceConstraintIterator();

        l += AbstractDatabase::doCallback(opt, primaryKey.getDropSql(getSqlName()), AbstractDatabase::AC_Drop, "primary key", primaryKey.getName(), name);
        return l;
    }

    #! drops the primary key from the table; if the table is known to be in the database already, then it is also dropped from the database immediately; otherwise it is only removed internally
    /** @par Example:
        @code{.py}
table.dropPrimaryKey();
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.
        @param lsql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return the primary key dropped from the table

        @throw PRIMARY-KEY-ERROR no primary key exists

        @note
        - this method retrieves the primary key definition from the database if none has already been defined
        - if there are known foreign contraints on the primary key, SQL for dropping those constraints is also included

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractPrimaryKey dropPrimaryKey(*reference lsql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();
        getPrimaryKeyUnlocked();
        if (primaryKey.empty())
            throw "PRIMARY-KEY-ERROR", sprintf("%s: has no primary key", getDesc());

        lsql = ();
        map execSql(lsql += $1.fk.getDropSql($1.table)), primaryKey.getSourceConstraintIterator();

        # drop pk from table if the table already exists in the DB
        execSql(lsql += primaryKey.getDropSql(getSqlName()));

        return remove primaryKey;
    }

    #! adds a unique constraint to the table; if the table is known to be in the database already, then the constraint is added to the database also immediately; otherwise it is only added internally and can be created when create() is called for example
    /** @par Example:
        @code{.py}
string sql;
AbstractUniqueConstraint c = table.addUniqueConstraint("uk_mytable", "name", ("index_tablespace": "index1"), \sql);
printf("%s;\n", sql);
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param cname the name of the new unique constraint
        @param cols a single column name or a list of columns that make up the unique constraint
        @param opt a hash of options for the new unique constraint; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::ConstraintOptions
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return an AbstractUniqueConstraint object corresponding to the unique constraint created

        @throw UNIQUE-CONSTRAINT-ERROR the table already has a constraint with the given name, invalid options or no
        columns were passed, or the name is not valid in its encoding
        @throw PRIMARY-KEY-ERROR a column is not a string, is not a column of the table, or its name is not valid in
        its encoding
        @throw OPTION-ERROR invalid or unsupported option passed

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractUniqueConstraint addUniqueConstraint(string cname, softlist cols, *hash<auto> opt, *reference<string> sql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();
        return getDescriptionForCaller(addUniqueConstraintUnlocked(cname, cols, opt, \sql));
    }

    #! returns an SQL string that can be used to add a unique constraint to the table
    /** @par Example:
        @code{.py}
string sql = table.getAddUniqueConstraintSql("uk_mytable", "name", ("index_tablespace": "index1"));
printf("%s;\n", sql);
        @endcode

        @param cname the name of the new unique constraint
        @param cols a single column name or a list of columns that make up the unique constraint
        @param ukopt a hash of options for the new unique constraint; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::ConstraintOptions
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return an SQL string that can be used to add a unique constraint to the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw UNIQUE-CONSTRAINT-ERROR the table already has a constraint with the given name, invalid options or no
        columns were passed, or the name is not valid in its encoding
        @throw PRIMARY-KEY-ERROR a column is not a string, is not a column of the table, or its name is not valid in
        its encoding

        @see inDb() for a method that tells if the table is already in the database or not

        @note if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    string getAddUniqueConstraintSql(string cname, softlist cols, *hash ukopt, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getAddUniqueConstraintSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        string sql;
        AbstractUniqueConstraint uk = addUniqueConstraintUnlockedIntern(cname, cols, ukopt, \sql);
        on_success if (opt.sql_callback_executed) {
            # set as constraint for the table
            if (!constraints)
                constraints @= new Constraints();
            constraints.add(cname, uk);
            manual = True;
        }
        return AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Add, "unique constraint", cname, getSqlName());
    }

    private AbstractUniqueConstraint addUniqueConstraintUnlocked(string cname, softlist cols, *hash<auto> opt, *reference<string> sql) {
        AbstractUniqueConstraint uk = addUniqueConstraintUnlockedIntern(cname, cols, opt, \sql);
        # add foreign constraint to table in the DB if the table already exists in the DB
        execSql(sql);
        # set as constraint for the table
        if (!constraints)
            constraints @= new Constraints();
        constraints.add(cname, uk);
        return uk;
    }

    private AbstractUniqueConstraint addUniqueConstraintUnlockedIntern(string cname, softlist cols, *hash<auto> opt,
            *reference<string> sql, bool generate_sql = True) {
        checkObjectNameEncoding("UNIQUE-CONSTRAINT-ERROR", "unique constraint", cname);
        getColumnsUnlocked();
        if (!manual)
            getIndexesUnlocked();

        # load constraints if needed, verify unique constraint name, validate/process options
        checkUniqueConstraintNameValidateOptions("UNIQUE-CONSTRAINT-ERROR", cname, getConstraintOptions(), \opt);

        if (!cols)
            throw "UNIQUE-CONSTRAINT-ERROR", sprintf("%s add unique constraint %s: no column names passed to "
                "%s::addUniqueConstraint()", getDesc(), DataProvider::AbstractDataProvider::getErrorName(cname),
                self.className());

        hash<auto> ch;
        while (cols) {
            auto v = shift cols;
            if (v.typeCode() != NT_STRING)
                throw "PRIMARY-KEY-ERROR", sprintf("%s add unique constraint %s: %y argument passed as column name to "
                    "%s::addUniqueConstraint(); expecting \"string\" (value: %s)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(cname), v.type(), self.className(),
                    DataProvider::AbstractDataProvider::getErrorValue(v));
            checkColumnNameEncoding("PRIMARY-KEY-ERROR", v, "add unique constraint", cname);
            if (!columns.hasKey(v))
                throw "PRIMARY-KEY-ERROR", sprintf("%s add unique constraint %s: table has no column named %y",
                    getDesc(), DataProvider::AbstractDataProvider::getErrorName(cname), v);
            ch{v} = columns{v};
        }

        preparePartitionAlignedOptionsUnlocked("CONSTRAINT-OPTION-ERROR", "unique constraint", cname, True, ch,
            \opt);

        # get the new constraint object
        AbstractUniqueConstraint c = addUniqueConstraintImpl(cname, ch, opt);

        # find matching index for unique constraint
        c.findMatchingIndex(indexes);

        if (generate_sql) {
            if (opt.partition_aligned) {
                prepareCreateSqlOptionsImpl(\opt);
            }
            sql = c.getCreateSql(getSqlName(), opt);
        }

        # return the new constraint
        return c;
    }

    #! adds an index to the table; if the table is already known to be in the database, then it is added in the database also immediately; otherwise it is only added internally and can be created when create() is called for example
    /** @par Example:
        @code{.py}
string sql;
AbstractIndex ix = table.addIndex("uk_mytable_name", True, "name", ("index_tablespace": "index1"), \sql);
printf("%s;\n", sql);
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param iname the name of the new index
        @param unique a flag to tell if the new index should be unique or not
        @param cols a single column name or a list of columns that make up the index
        @param opt a hash of options for the new index; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::IndexOptions
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return an AbstractIndex object corresponding to the index created

        @throw INDEX-ERROR the table already has an index with the given name or invalid columns or options were
        passed, or the name or a column name is not valid in its encoding

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractIndex addIndex(string iname, bool unique, softlist cols, *hash<auto> opt, *reference<string> sql) {
        # the method takes SQL text from the caller (an index expression, written for an index column that is not a
        # column of the table), which runs on the connection: code restricted from database access calls it only on an
        # object that it created, as for tryExecRaw(); the check is in this method itself, as it reads the frame of the
        # method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();

        return getDescriptionForCaller(addIndexUnlocked(iname, unique, cols, opt, \sql));
    }

    #! returns an SQL string that can be used to add an index to the table
    /** @par Example:
        @code{.py}
string sql = table.getAddIndexSql("uk_mytable_name", True, "name", ("index_tablespace": "index1"));
printf("%s;\n", sql);
        @endcode

        @param iname the name of the new index
        @param unique a flag to tell if the new index should be unique or not
        @param cols a single column name or a list of columns that make up the index
        @param ixopt a hash of options for the new index; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::IndexOptions
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return an SQL string that can be used to add an index to the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw INDEX-ERROR the table already has an index with the given name or invalid columns or options were
        passed, or the name or a column name is not valid in its encoding

        @see inDb() for a method that tells if the table is already in the database or not

        @note if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    string getAddIndexSql(string iname, bool unique, softlist cols, *hash<auto> ixopt, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getAddIndexSql", True);
        }
        # the method takes SQL text from the caller (an index expression, written for an index column that is not a
        # column of the table), which runs on the connection: code restricted from database access calls it only on an
        # object that it created, as for tryExecRaw(); the check is in this method itself, as it reads the frame of the
        # method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        string sql;
        AbstractIndex ix = addIndexUnlockedIntern(iname, unique, cols, ixopt, \sql);
        on_success if (opt.sql_callback_executed) {
            # set as index for the table
            indexes.add(iname, ix);
            manual = True;
        }
        return AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Add, "index", iname, getSqlName());
    }

    private AbstractIndex addIndexUnlocked(string iname, bool unique, softlist cols, *hash<auto> opt, *reference<string> sql) {
        AbstractIndex ix = addIndexUnlockedIntern(iname, unique, cols, opt, \sql);
        execSql(sql);
        # set as index for the table
        indexes.add(iname, ix);
        if (ix.unique && uniqueIndexCreatesConstraintImpl()) {
            getConstraintsUnlocked();
            if (!constraints.hasKey(ix.name)) {
                # the index is the constraint, so there is no SQL for the constraint
                AbstractUniqueConstraint uk = addUniqueConstraintUnlockedIntern(iname, cols, opt, NOTHING, False);
                uk.setIndexBase(ix.name);
                if (!constraints)
                    constraints @= new Constraints();
                constraints.add(iname, uk);
                ix.setSupportingConstraint(uk);
            }
        }
        return ix;
    }

    private AbstractIndex addIndexUnlockedIntern(string iname, bool unique, softlist cols, *hash<auto> opt, *reference<string> sql) {
        checkObjectNameEncoding("INDEX-ERROR", "index", iname);
        getColumnsUnlocked();
        if (inDb)
            getIndexesUnlocked();

        if (!indexes)
            indexes @= new Indexes();
        else if (indexes.hasKey(iname))
            throw "INDEX-ERROR", sprintf("%s: already has an index named %s with columns: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(iname), indexes{iname}.columns.keys());

        if (!cols)
            throw "INDEX-ERROR", sprintf("%s: no column names passed to %s::addIndex()", getDesc(), self.className());

        # an index expression and the predicate of a partial index are written into the DDL as they are, and have
        # no structured form: code whose sandbox refuses SQL text gives neither (qore#9135)
        *hash<ImmediateCallerInfo> caller;
        bool check_sql = !SandboxManager::isCallerRawSqlAllowed();
        if (check_sql) {
            caller = SandboxManager::getImmediateCaller();
        }

        hash<auto> ch;
        while (cols) {
            auto v = shift cols;
            if (v.typeCode() != NT_STRING)
                throw "INDEX-ERROR", sprintf("%s: %y argument passed as column name to %s::addIndex(); expecting "
                    "\"string\" (value: %s)", getDesc(), v.type(), self.className(),
                    DataProvider::AbstractDataProvider::getErrorValue(v));
            checkColumnNameEncoding("INDEX-ERROR", v, "add index", iname);
            # only check for column if the index is not a function index
            if (!columns.hasKey(v)) {
                if (check_sql) {
                    sqlutil_check_caller_sql_fragment(caller, "index_expression", v, NOTHING,
                        sprintf("the index expression %y of index %y", v, iname));
                }
                # actually the original check for /\(.*\)/ in the value is not correct.
                # DBMS usually allow to specify special types of func. indexes. Like eg.
                # Oracle's "foo desc", PGSQL "collate" etc. All these constructs are
                # without () inside.
                ch{v} = {};
            }
            else
                ch{v} = columns{v};
        }

        # validate options
        hash<auto> ixopt = getIndexOptions();
        validateOptionsIntern("INDEX-ERROR", ixopt, \opt);
        if (check_sql && exists opt.where) {
            sqlutil_check_caller_sql_fragment(caller, "index_where", opt.where, NOTHING,
                sprintf("the predicate %y of index %y", opt.where, iname));
        }

        preparePartitionAlignedOptionsUnlocked("INDEX-OPTION-ERROR", "index", iname, unique, ch, \opt);

        # get the new index object
        AbstractIndex ix = addIndexImpl(iname, unique, ch, opt);

        # add index to table in the DB if the table already exists in the DB
        if (opt.partition_aligned) {
            prepareCreateSqlOptionsImpl(\opt);
        }
        sql = ix.getCreateSql(getSqlName(), opt);

        # return the new index
        return ix;
    }

    #! renames an existing index; if the table is already known to be in the database, then the changes are effected in the database also immediately; otherwise it is only updated internally
    /** @par Example:
        @code{.py}
AbstractIndex ix = table.renameIndex("uk_table_name", "unique_table_name");
        @endcode

        @param old_name the current name of the index
        @param new_name the new name for the index
        @param sql an optional reference to a list of strings to retrieve the SQL used to modify the table (only
        executed if the table is already in the database); an index that the database cannot rename
        (@ref SqlUtil::AbstractIndex::supportsRename() "AbstractIndex::supportsRename()") is renamed in the table's
        description only, and keeps its name in the database, and the list is empty
        @return the index object that was updated

        @throw INDEX-ERROR if the old index does not exist in the table or if the new index name already exists

        @since SqlUtil 3.11.0 the SQL is returned in a list of strings instead of one string
    */
    AbstractIndex renameIndex(string old_name, string new_name, *reference<softlist<string>> sql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();
        getIndexesUnlocked();

        AbstractIndex ix;

        code rename;

        # a name that is not valid in its encoding is the name of no index: a UTF-16 one raised
        # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        if (!indexes || DataProvider::AbstractDataProvider::isEncodingInvalid(old_name) || !indexes.hasKey(old_name))
            throw "INDEX-ERROR", sprintf("%s: has no index %s; valid index: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(old_name), indexes.keys());

        ix = indexes{old_name};
        rename = sub () { indexes.renameKey(old_name, new_name); };

        # rename index in table if the table already exists in the DB; an index that the database cannot rename is
        # renamed in the description of the table only, and keeps its name in the database
        softlist<string> rename_sql = ix.supportsRename() ? ix.getRenameSql(getSqlName(), new_name) : ();
        sql = rename_sql;
        execSql(rename_sql);

        ix.rename(new_name);

        # rename index in container structure
        rename();

        # return the updated index
        return getDescriptionForCaller(ix);
    }

    #! drops the given index from the table; if the table is known to be in the database already, then it is also dropped from the database immediately; otherwise it is only removed internally
    /** @par Example:
        @code{.py}
table.dropIndex("uk_mytable_name");
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param iname the name of the index to drop
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return the index dropped from the table

        @throw INDEX-ERROR the given index does not exist

        @note this method retrieves all current index definitions from the database if none have already been defined

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractIndex dropIndex(string iname, *reference<string> sql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();
        getIndexesUnlocked();
        # a name that is not valid in its encoding is the name of no index: a UTF-16 one raised
        # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(iname) || !indexes.hasKey(iname))
            throw "INDEX-ERROR", sprintf("%s: has no index %s; valid indexes: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(iname), indexes.keys());

        # drop index from table if the table already exists in the DB
        execSql(sql = indexes{iname}.getDropSql(getSqlName()));

        # remove from index structure and return removed index
        return indexes.take(iname);
    }

    #! gets the SQL that can be used to drop an index from the table
    /** @par Example:
        @code{.py}
string sql = table.getDropIndexSql("uk_mytable_name");
        @endcode

        @param iname the name of the index to drop
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return the SQL that can be used to drop an index from the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw INDEX-ERROR the given index does not exist in the table

        @note
        - this method retrieves current index definitions from the database if not already loaded or defined
        - if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @see inDb() for a method that tells if the table is already in the database or not

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    string getDropIndexSql(string iname, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getDropIndexSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        getIndexesUnlocked();
        # a name that is not valid in its encoding is the name of no index: a UTF-16 one raised
        # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(iname) || !indexes.hasKey(iname))
            throw "INDEX-ERROR", sprintf("%s: has no index %s; valid indexes: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(iname), indexes.keys());

        on_success if (opt.sql_callback_executed)
            indexes.take(iname);

        return AbstractDatabase::doCallback(opt, indexes{iname}.getDropSql(getSqlName()), AbstractDatabase::AC_Drop, "index", iname, name);
    }

    #! adds a foreign constraint to the table; if the table is already known to be in the database, then it is added in the database also immediately; otherwise it is only added internally and can be created when create() is called for example
    /** @par Example:
        @code{.py}
string sql;
AbstractForeignConstraint fc = table.addForeignConstraint("fk_mytable_other_table", ("name", "version"), "other_table", NOTHING, \sql);
printf("%s;\n", sql);
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param cname the name of the new foreign constraint
        @param cols a single column name or a list of columns in the local table that make up the foreign constraint
        @param table the name of the other table that the constraint targets
        @param tcols a single column name or a list of columns in the foreign table or @ref nothing meaning that the column names are the same as in the local table; if column names are given the same number of columns must be given in the local and foreign tables
        @param opt a hash of options for the new foreign constraint; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::ForeignConstraintOptions
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database); the reference is set to an empty string for a table that is not in the database if the database cannot add a foreign constraint to an existing table (ex: SQLite), as the constraint is then created with the table by create()

        @return an AbstractForeignConstraint object corresponding to the foreign constraint created

        @throw FOREIGN-CONSTRAINT-ERROR the table already has a constraint with the given name or invalid columns or
        options were passed, or the name, the target table's name, or the name of a column or of a target column is
        not valid in its encoding
        @throw TABLE-ACCESS-DENIED a \c table_cache option is given, the calling code has no access of its own to the
        application's data (see @ref sqlutil_sandbox_table_names), it did not create this object with a datasource
        that it gave, and it could not get the target table from its name (see getSubtableFromString()): such code
        gets no table object of another table of a connection that it does not own, also not in its cache (since
        %SqlUtil 3.11.0)
        @throw PERMISSION-DENIED the \c table_cache option holds the target table on another datasource, which the
        calling code may not change (see @ref sqlutil_sandbox_object_changes; since %SqlUtil 3.11.0)

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractForeignConstraint addForeignConstraint(string cname, softlist cols, string table, *softlist tcols, *hash<auto> opt, *reference<string> sql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();

        return getDescriptionForCaller(addForeignConstraintUnlocked(cname, cols, table, tcols, opt, \sql));
    }

    #! returns an SQL string that can be used to add a foreign constraint to the table
    /** @par Example:
        @code{.py}
string sql = table.getAddForeignConstraintSql("fk_mytable_other_table", ("name", "version"), "other_table");
printf("%s;\n", sql);
        @endcode

        @param cname the name of the new foreign constraint
        @param cols a single column name or a list of columns in the local table that make up the foreign constraint
        @param table the name of the other table that the constraint targets
        @param tcols a single column name or a list of columns in the foreign table or @ref nothing meaning that the column names are the same as in the local table; if column names are given the same number of columns must be given in the local and foreign tables
        @param fkopt a hash of options for the new foreign constraint; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::ForeignConstraintOptions
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return an SQL string that can be used to add a foreign constraint to the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw FOREIGN-CONSTRAINT-ERROR the table already has a constraint with the given name or invalid columns or
        options were passed, or the name, the target table's name, or the name of a column or of a target column is
        not valid in its encoding
        @throw TABLE-ACCESS-DENIED a \c table_cache option is given, the calling code has no access of its own to the
        application's data (see @ref sqlutil_sandbox_table_names), it did not create this object with a datasource
        that it gave, and it could not get the target table from its name (see getSubtableFromString()): such code
        gets no table object of another table of a connection that it does not own, also not in its cache (since
        %SqlUtil 3.11.0)

        @see inDb() for a method that tells if the table is already in the database or not

        @note if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection or, with a \c table_cache option, change
        the cached target table (see @ref sqlutil_sandbox_object_changes; since %SqlUtil 3.11.0)
    */
    string getAddForeignConstraintSql(string cname, softlist cols, string table, *softlist tcols, *hash fkopt, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getAddForeignConstraintSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        # the option records the constraint, which the database does not have, in the cached target table as well
        # (qore#8947): checked before the SQL is built from the target's description, and again for the target that
        # the constraint names
        if (opt.sql_callback_executed) {
            checkCallerMayChangeCachedTarget(opt.table_cache, table, "getAddForeignConstraintSql", False);
        }
        string sql;
        AbstractForeignConstraint fk = addForeignConstraintUnlockedIntern(cname, cols, table, tcols, fkopt, \sql);
        if (opt.sql_callback_executed) {
            checkCallerMayChangeCachedTarget(opt.table_cache, fk.target.table, "getAddForeignConstraintSql", False);
        }
        on_success if (opt.sql_callback_executed) {
            # update cached tables with foreign constraint source info and set it as foreign constraint for the table
            setForeignConstraintIntern(cname, fk, opt.table_cache, "getAddForeignConstraintSql", False);
            manual = True;
        }
        return AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Add, "foreign constraint", cname, getSqlName());
    }

    # Use the same catalog lookup and name casing for a new foreign key target. Never pass the source
    # table's cache or template to the new table.
    private:internal AbstractTable newForeignConstraintTargetTable(string table) {
        Table t(ds, table, {"datasource_of": self, "native_case": native_case}
            + (opts.base_tables_only ? {"base_tables_only": True} : NOTHING)
            + (callerGaveDatasource() ? {"caller_datasource": True} : NOTHING));
        return t.getTable();
    }

    private Columns getReferencedTableColumnsUnlocked(string table, *Tables cache, string err = "FOREIGN-CONSTRAINT-ERROR") {
        if (isForeignConstraintTarget(table, cache)) {
            getColumnsUnlocked();
            return columns;
        }
        # another table is used only if the caller could get it from its name, with a table cache or without one
        # (qore#8947): the foreign constraint names the table in the SQL and makes it check the values of this table,
        # which tells the caller whether a value is in it, whatever table object of that name the cache has
        checkCallerTableCacheName(table);
        AbstractTable target;
        if (cache.hasKey(table)) {
            target = cache{table};
        } else {
            # a target table of an object that the calling code created with a datasource that it gave is such an
            # object as well, for the same code
            # an object of this object's connection, which belongs to this object's owner from its creation (qore#8977)
            target = newForeignConstraintTargetTable(table);
            if (!cache) {
                # a new table object that no cache and no other table holds, so no code reaches it: its columns are
                # held by this table alone, and the two tables share nothing (qore#8947)
                return target.describeIntern();
            }
            #printf("*** adding %s to cache\n", name);
            cache.add(table, target);
        }
        # the columns are stored in the targets of the foreign constraints of this table (the drivers keep them with
        # Columns::subset()): this table holds the target table's own column objects only if the two tables share
        # their description objects, otherwise description copies (qore#8947)
        return sharesDescriptionsWith(target)
            ? target.describeIntern()
            : cast<Columns>(AbstractTable::copyDescription(target.describeIntern()));
    }

    # the policy of getSubtableFromString() for the table with the given name that this object names for the calling
    # code in the SQL of a foreign constraint, or creates for it in a table cache that the code gave: code restricted
    # from database access gets no other table of a connection that it does not own (qore#8947), unless it created
    # this object with a datasource that it gave itself, with which it reaches the table by its name anyway
    private:internal checkCallerTableCacheName(string table) {
        if (callerGaveDatasource() || !sqlutil_caller_lacks_host_data_access() || isOwnTableName(table)
                || callerOwnsConnection()) {
            return;
        }
        throw "TABLE-ACCESS-DENIED", sprintf("%s: the calling code is restricted or may not access a database, so "
            "no table object of the table %y on this connection is added to the table cache that it gave (see "
            "AbstractTable::getSubtableFromString())", getDesc(), table);
    }

    # returns True if the code of the calling Program created this object for code without access of its own to the
    # application's data with a datasource that it gave (qore#8947; see the member caller_datasource_pgm): only that
    # code, not other code that holds the object, such as other restricted code that it gives the object to
    private:internal bool callerGaveDatasource() {
        return exists caller_datasource_pgm && caller_datasource_pgm == SandboxManager::getCallerProgramId();
    }

    # returns True if the calling code, which has no access of its own to the application's data, owns this table or
    # its connection, so that it gets the connection's tables from their names (qore#8947): code that is not
    # restricted from database access owns the connection of every table that it holds, as it gets the connection
    # itself (see sqlutil_caller_owns_connection()); code restricted from database access owns only the connection of
    # a table that it owns (it created the table with a datasource that it holds), the same test as for the connection
    # itself (see sqlutil_caller_owns_object_connection()), except that trusted code that acts for such code with a
    # name that it gives (a closure of the host that restricted code calls) owns no table of its own Program by the
    # table's owner here (qore#8947): the owner is the code itself, the code of a Program with a restriction
    private:internal bool callerOwnsConnection() {
        if (!sqlutil_caller_owns_object_connection(getDatasourceOwner(), ds)) {
            return False;
        }
        if (sqlutil_caller_owns_connection(ds)) {
            return True;
        }
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        return exists caller && caller.restricted;
    }

    # refuses a change of this object that the database is not changed with, unless the code that the library acts for
    # may use the object's connection itself (see callerMayUseConnection()): under Option C, a borrower that is not
    # restricted from database access may use and change a lent table (and every other holder of that same table object
    # sees the change, so hosts must lend each tenant its own object); code restricted from database access may do so
    # only on an object that it owns.  The sql_callback_executed option of the get*Sql() methods (\a option) applies
    # the change that the SQL makes to this object, and rename(), setInDb() and setTempScope() change its name or its
    # state without the database.  The decision is about the code that the library acts for, not about the method's
    # immediate caller, so a wrapper or a table cache that forwards the call does not pass it
    private:internal checkCallerMayChangeObject(string meth, bool option = False) {
        if (!callerMayUseConnection()) {
            throw "PERMISSION-DENIED", sprintf("%s: %s(): the calling code is restricted, a tenant or may not access a "
                "database and may not use this table's connection, so it cannot change the table object without the "
                "database%s", getDesc(), meth, option ? " (the \"sql_callback_executed\" option)" : "");
        }
    }

    # refuses to record a foreign constraint of this table as a source constraint of the target table in a table cache
    # unless the code that the library acts for may change the target table (see checkCallerMayChangeObject()), so that
    # a cache does not change a table that the code may not change, which other code shares (qore#8947): a constraint
    # that the database does not have (\a executed is False, the sql_callback_executed option) or that is in another
    # connection's database than the target table's would change the description that the owner's SQL is written from
    # (the foreign constraints that a change of the target drops); the target is this table itself (whose change is
    # checked by the caller) or a table of this connection for a constraint in the database, which the record describes
    # as it is
    private:internal checkCallerMayChangeCachedTarget(*Tables cache, string target, string meth, bool executed) {
        if (!cache || !cache.hasKey(target)) {
            return;
        }
        AbstractTable t = cache{target};
        if (t == self || (executed && t.usesDatasource(ds))) {
            return;
        }
        t.checkCallerMayChangeObject(meth + "() (the cached target table of a foreign constraint)");
    }

    private AbstractForeignConstraint addForeignConstraintUnlocked(string cname, softlist cols, string table, *softlist tcols, *hash<auto> opt, *reference<string> sql) {
        # the constraint is recorded in the cached target table as well: checked before the SQL is built from the
        # target's description and the database is changed, and again for the target that the constraint names
        # (qore#8947)
        checkCallerMayChangeCachedTarget(opt.table_cache, table, "addForeignConstraint", True);
        # a table that is not in the database gets the constraint with create(): the SQL to add it to an existing
        # table is only given, not executed, so it is not written for a database that cannot add one, and the
        # caller's variable gets an empty string, not the SQL of an earlier call (qore#9421)
        bool generate_sql = inDb || canAddForeignConstraintToExistingTableImpl();
        AbstractForeignConstraint fk = addForeignConstraintUnlockedIntern(cname, cols, table, tcols, opt, \sql,
            generate_sql);
        if (!generate_sql) {
            sql = "";
        }
        checkCallerMayChangeCachedTarget(opt.table_cache, fk.target.table, "addForeignConstraint", True);
        execSql(sql);
        setForeignConstraintIntern(cname, fk, opt.table_cache, "addForeignConstraint", True);
        return fk;
    }

    #! sets a foreign constraint of the table and records it as a source constraint of the cached target table
    /** The record in the cached target table is checked as a constraint that the database does not have: the calling
        code must be able to change the target table unless it is this table (qore#8947)
    */
    private setForeignConstraintUnlocked(string cname, AbstractForeignConstraint fk, *hash<auto> opt) {
        setForeignConstraintIntern(cname, fk, opt.table_cache, "setForeignConstraint", False);
    }

    # sets a foreign constraint of the table and records it as a source constraint of the target table in the given
    # table cache (see recordSourceConstraint())
    private:internal setForeignConstraintIntern(string cname, AbstractForeignConstraint fk, *Tables cache,
            string meth, bool executed) {
        # update cached tables with foreign constraint source info
        recordSourceConstraint(cache, fk, meth, executed);

        # set as foreign constraint for the table
        if (!foreignConstraints)
            foreignConstraints @= new ForeignConstraints();
        foreignConstraints.add(cname, fk);
    }

    # records a foreign constraint of this table as a source constraint of its target table in a table cache, if the
    # cache holds the target table: with getReferencedTableColumnsUnlocked() (the columns of the target of a foreign
    # constraint), the only place where the library stores a description object of one table in another table
    # (qore#8947).  The record changes the target table object, so the calling code must be able to
    # change it (see checkCallerMayChangeCachedTarget(); \a executed: the database has the constraint).  The target
    # table gets the constraint object itself only if it is this table or a table of this table's connection and
    # owner, which the same code may change (callerMayUseConnection() decides from the connection and the owner
    # alone); any other target table gets a description copy, so that no code reaches the constraint object of a
    # table through another table that it may change: a table that the host lent to code that may not use its
    # connection keeps its constraints when the host records them in a table of the code's own in the code's cache,
    # whatever the code then does with that table's description objects (it sets their members, puts them in another
    # table, or renames the table in the cache)
    private:internal recordSourceConstraint(*Tables cache, AbstractForeignConstraint fk, string meth, bool executed) {
        if (!cache || !cache.hasKey(fk.target.table)) {
            return;
        }
        checkCallerMayChangeCachedTarget(cache, fk.target.table, meth, executed);
        AbstractTable t = cache{fk.target.table};
        t.addSourceConstraint(getSqlName(), sharesDescriptionsWith(t) ? fk : AbstractTable::copyDescription(fk));
    }

    # returns True if the given table is this table, or a table of this table's connection and owner that may share
    # description objects with it, and marks both as sharing them (qore#8947): the code that may change one of them
    # may change the other, as callerMayUseConnection() and the checks of the description methods decide from the
    # connection and the owner alone, so a description object of this table that is stored in the other one gives no
    # code a reference that it could not get from this table.  The connection and the owner must be the ones that the
    # tables had when their description objects were handed out: a table whose owner or connection changed after it
    # had description objects (pair_changed, see ownerChanging()) shares none, as code may hold them from before; and
    # neither table changes its owner or connection once they share (shares_descriptions)
    private:internal bool sharesDescriptionsWith(AbstractTable t) {
        if (t == self) {
            return True;
        }
        if (pair_changed || t.pair_changed || !t.usesDatasource(ds)
                || t.getDatasourceOwner() !== getDatasourceOwner()) {
            return False;
        }
        shares_descriptions = True;
        t.shares_descriptions = True;
        return True;
    }

    # returns True if the table has description objects, which code may hold
    private:internal bool hasDescriptionObjects() {
        return exists columns || exists primaryKey || exists indexes || exists foreignConstraints
            || exists constraints || exists triggers;
    }

    # called before the owner (the library's helpers AbstractSqlUtilBase::passDatasourceOwner() and
    # AbstractSqlUtilBase::takeDatasourceOwnerOf()) or the connection
    # (setDatasource()) of this table changes (qore#8947): the description objects that the table shares with
    # another table (see sharesDescriptionsWith()) would be reached through it under the new owner or connection, so
    # the change is refused; the description objects that the table has may be held by code from before the change, so
    # it shares none with another table afterwards.  final: a subclass does not skip it
    final private ownerChanging(string meth) {
        if (shares_descriptions) {
            throw "PERMISSION-DENIED", sprintf("%s: %s(): the table shares description objects with another table of "
                "its connection and owner (a table of a table cache, or a copy of the table), so its owner and its "
                "connection are not changed; use a new table object", getDesc(), meth);
        }
        if (hasDescriptionObjects()) {
            pair_changed = True;
        }
    }

    private AbstractForeignConstraint addForeignConstraintUnlockedIntern(string cname, softlist cols, string table,
            *softlist tcols, *hash<auto> opt, *reference<string> sql, bool generate_sql = True) {
        checkObjectNameEncoding("FOREIGN-CONSTRAINT-ERROR", "foreign constraint", cname);
        checkObjectNameEncoding("FOREIGN-CONSTRAINT-ERROR", "target table", table);
        getColumnsUnlocked();
        # load constraints if needed, verify unique constraint name, validate/process options
        checkUniqueConstraintNameValidateOptions("FOREIGN-CONSTRAINT-ERROR", cname, getForeignConstraintOptions(), \opt);

        if (opt.initially_deferred && !opt.deferrable) {
            throw "FOREIGN-CONSTRAINT-ERROR", sprintf("%s: foreign constraint %s: initially_deferred requires "
                "deferrable", getDesc(), DataProvider::AbstractDataProvider::getErrorName(cname));
        }
        if (opt.deferrable && !supportsDeferrableForeignConstraintsImpl()) {
            throw "FOREIGN-CONSTRAINT-ERROR", sprintf("%s: database driver %y does not support deferrable foreign "
                "constraints", getDesc(), ds.getDriverName());
        }

        if (!cols)
            throw "FOREIGN-CONSTRAINT-ERROR", sprintf("%y: no column names passed to %s::addForeignConstraint()", getDesc(), self.className());

        hash<auto> ch;
        while (cols) {
            auto v = shift cols;
            if (v.typeCode() != NT_STRING)
                throw "FOREIGN-CONSTRAINT-ERROR", sprintf("%y: %y argument passed as column name to "
                    "%s::addForeignConstraint(); expecting \"string\" (value: %s)", getDesc(), v.type(),
                    self.className(), DataProvider::AbstractDataProvider::getErrorValue(v));
            checkColumnNameEncoding("FOREIGN-CONSTRAINT-ERROR", v, "add foreign constraint", cname);
            if (!columns.hasKey(v))
                throw "FOREIGN-CONSTRAINT-ERROR", sprintf("%y: has no column named %y", getDesc(), v);
            ch{v} = columns{v};
        }

        if (!tcols)
            tcols = ch.keys();

        # get target table description
        Columns targ_cols = getReferencedTableColumnsUnlocked(table, opt.table_cache);
        hash tch;
        while (tcols) {
            auto v = shift tcols;
            if (v.typeCode() != NT_STRING)
                throw "FOREIGN-CONSTRAINT-ERROR", sprintf("%y target %y: %y argument passed as target column name to "
                    "%s::addForeignConstraint(); expecting \"string\" (value: %s)", getDesc(), table, v.type(),
                    self.className(), DataProvider::AbstractDataProvider::getErrorValue(v));
            checkColumnNameEncoding("FOREIGN-CONSTRAINT-ERROR", v, "add foreign constraint", cname, "target column");
            if (!targ_cols.hasKey(v))
                throw "FOREIGN-CONSTRAINT-ERROR", sprintf("%y target %y: target table has no column named %y", getDesc(), table, v);
            tch{v} = targ_cols{v};
        }

        # get the new foreign constraint object
        AbstractForeignConstraint fk = addForeignConstraintImpl(cname, ch, table, tch, opt);

        # set the referential actions on the constraint, in a driver-independent way, so that a driver whose
        # addForeignConstraintImpl() does not set them still gets them (validated against @ref fk_actions)
        if (opt.hasKey("on_delete")) {
            fk.on_delete = normalize_fk_action(opt.on_delete, "on_delete");
        }
        if (opt.hasKey("on_update")) {
            fk.on_update = normalize_fk_action(opt.on_update, "on_update");
        }

        if (generate_sql) {
            sql = fk.getCreateSql(getSqlName());
        }

        # return the new foreign constraint
        return fk;
    }

    #! drops a foreign constraint from the table; if the table is known to be in the database already, then it is also dropped from the database immediately; otherwise it is only removed internally
    /** @par Example:
        @code{.py}
table.dropForeignConstraint("uk_mytable_name");
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param cname the name of the foreign constraint to drop
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return the foreign constraint dropped from the table

        @throw FOREIGN-CONSTRAINT-ERROR the given constraint does not exist

        @note this method retrieves all current foreign constraint definitions from the database if none have already been defined

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractForeignConstraint dropForeignConstraint(string cname, *reference<string> sql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();
        getForeignConstraintsUnlocked();
        # a name that is not valid in its encoding is the name of no foreign constraint: a UTF-16 one raised
        # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(cname) || !foreignConstraints.hasKey(cname))
            throw "FOREIGN-CONSTRAINT-ERROR", sprintf("%s: has no foreign constraint %s; valid foreign constraints: "
                "%y", getDesc(), DataProvider::AbstractDataProvider::getErrorName(cname), foreignConstraints.keys());

        # drop foreign constraint from table if the table already exists in the DB
        execSql(sql = foreignConstraints{cname}.getDropSql(getSqlName()));

        # remove from foreign constraint structure and return removed foreign constraint
        return foreignConstraints.take(cname);
    }

    #! removes the named foreign constraint from the table; no SQL is executed in any case, only the named foreign constraint is removed from the table definition
    /** @par Example:
        @code{.py}
table.removeForeignConstraint("uk_mytable_name");
        @endcode

        @param cname the name of the foreign constraint to remove

        @return the foreign constraint removed from the table

        @throw FOREIGN-CONSTRAINT-ERROR the given constraint does not exist

        @note this method retrieves all current foreign constraint definitions from the database if none have already been defined

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractForeignConstraint removeForeignConstraint(string cname) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();
        getForeignConstraintsUnlocked();
        # a name that is not valid in its encoding is the name of no foreign constraint: a UTF-16 one raised
        # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(cname) || !foreignConstraints.hasKey(cname))
            throw "FOREIGN-CONSTRAINT-ERROR", sprintf("%s: has no foreign constraint %s; valid foreign constraints: "
                "%y", getDesc(), DataProvider::AbstractDataProvider::getErrorName(cname), foreignConstraints.keys());

        # remove from foreign constraint structure and return removed foreign constraint
        return foreignConstraints.take(cname);
    }

    #! adds a check constraint to the table; if the table is already known to be in the database, then it is added in the database also immediately; otherwise it is only added internally and can be created when create() is called for example
    /** @par Example:
        @code{.py}
string sql;
AbstractCheckConstraint cc = table.addCheckConstraint("check_mytable_id", "id > 10", NOTHING, \sql);
printf("%s;\n", sql);
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param cname the name of the new constraint
        @param src the source of the constraint clause
        @param opt a hash of options for the new constraint; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::ConstraintOptions
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return an AbstractCheckConstraint object corresponding to the check constraint created

        @throw CHECK-CONSTRAINT-ERROR the table already has a constraint with the given name or invalid columns or options were passed

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractCheckConstraint addCheckConstraint(string cname, string src, *hash<auto> opt, *reference<string> sql) {
        # the method takes SQL text from the caller (the source of a check constraint), which runs on the connection:
        # code restricted from database access calls it only on an object that it created, as for tryExecRaw(); the
        # check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "the source of a check constraint");
        }
        l.lock();
        on_exit l.unlock();
        return getDescriptionForCaller(addCheckConstraintUnlocked(cname, src, opt, \sql));
    }

    #! returns an SQL string that can be used to add a check constraint to the table
    /** @par Example:
        @code{.py}
string sql = table.getAddCheckConstraintSql("check_mytable_id", "id > 10");
printf("%s;\n", sql);
        @endcode

        @param cname the name of the new constraint
        @param src the source of the constraint clause
        @param copt a hash of options for the new constraint; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::ConstraintOptions
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return an SQL string that can be used to add a check constraint to the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw CHECK-CONSTRAINT-ERROR the table already has a constraint with the given name or invalid columns or options were passed

        @see inDb() for a method that tells if the table is already in the database or not

        @note if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    string getAddCheckConstraintSql(string cname, string src, *hash copt, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getAddCheckConstraintSql", True);
        }
        # the method takes SQL text from the caller (the source of a check constraint), which runs on the connection:
        # code restricted from database access calls it only on an object that it created, as for tryExecRaw(); the
        # check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "the source of a check constraint");
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        string sql;
        # only the SQL: the constraint is not created in the database; the object gets it below with the option
        AbstractCheckConstraint cc = addCheckConstraintUnlockedIntern(cname, src, copt, \sql);
        on_success if (opt.sql_callback_executed) {
            # set as constraint for the table
            if (!constraints)
                constraints @= new Constraints();
            constraints.add(cname, cc);
            manual = True;
        }
        return AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Add, "check constraint", cname, getSqlName());
    }

    private AbstractCheckConstraint addCheckConstraintUnlocked(string cname, string src, *hash<auto> opt, *reference<string> sql) {
        AbstractCheckConstraint cc = addCheckConstraintUnlockedIntern(cname, src, opt, \sql);
        execSql(sql);

        # set as constraint for the table
        if (!constraints)
            constraints @= new Constraints();
        constraints.add(cname, cc);

        # return the new constraint
        return cc;
    }

    private AbstractCheckConstraint addCheckConstraintUnlockedIntern(string cname, string src, *hash<auto> opt, *reference<string> sql) {
        # load constraints if needed, verify unique constraint name, validate/process options
        checkUniqueConstraintNameValidateOptions("CHECK-CONSTRAINT-ERROR", cname, getConstraintOptions(), \opt);

        # get the new constraint object
        AbstractCheckConstraint cc = addCheckConstraintImpl(cname, src, opt);

        # resolve catalog name if open before generating ALTER TABLE SQL (qore#10432)
        prepareCatalogName();

        # get the sql creation string
        sql = cc.getCreateSql(getSqlName());

        # return the new constraint
        return cc;
    }

    #! renames an existing constraint; this can be any constraint on the table, a primary key, a foreign key constraint, or a generic constraint; if the table is already known to be in the database, then the changes are effected in the database also immediately; otherwise it is only updated internally
    /** @par Example:
        @code{.py}
AbstractConstraint con = table.renameConstraint("pk_table_name", "pkey_table_name");
        @endcode

        @param old_name the current name of the constraint
        @param new_name the new name for the constraint
        @param lsql an optional reference to a list of strings to retrieve the SQL used to modify the constraint (only executed if the table is already in the database)
        @return the constraint object that was updated

        @note a constraint that the database cannot rename
        (@ref SqlUtil::AbstractConstraint::supportsRename() "AbstractConstraint::supportsRename()") is renamed in the
        table's description only, and \a lsql is an empty list

        @throw CONSTRAINT-ERROR if the old constraint does not exist in the table or if the new constraint name already exists
    */
    AbstractConstraint renameConstraint(string old_name, string new_name, *reference lsql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();
        getAllConstraintsUnlocked();

        AbstractConstraint c;

        code rename;

        if (DataProvider::AbstractDataProvider::isEncodingInvalid(old_name)) {
            # a name that is not valid in its encoding is the name of no constraint: a UTF-16 one raised
            # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        } else if (constraints && constraints.hasKey(old_name)) {
            c = constraints{old_name};
            rename = sub () { constraints.renameKey(old_name, new_name); };
        } else {
            if (inDb) {
                getPrimaryKeyUnlocked();
                if (!primaryKey.empty() && primaryKey.getName() == old_name) {
                    c = primaryKey;
                    # no need to update any container if the primary key is being updated
                    rename = sub () { };
                } else {
                    getForeignConstraintsUnlocked();
                    if (foreignConstraints && foreignConstraints.hasKey(old_name)) {
                        c = foreignConstraints{old_name};
                        rename = sub () { foreignConstraints.take(old_name); };
                    }
                }
            }
        }

        if (!c) {
            list cl = ();
            # get a list of all constraint names
            cl += constraints.keys();
            if (!primaryKey.empty())
                cl += primaryKey.getName();
            if (foreignConstraints)
                cl += foreignConstraints.keys();
            throw "CONSTRAINT-ERROR", sprintf("%s: has no constraint %s; valid constraints: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(old_name), cl);
        }

        # rename foreign constraint in table if the table already exists in the DB; a constraint that the database
        # cannot rename is renamed in the description of the table only
        if (c.supportsRename()) {
            execSql(lsql = c.getRenameSql(getSqlName(), new_name));
        } else {
            lsql = ();
        }

        c.rename(new_name);

        # rename constraint in container structure
        rename();

        # return the updated constraint
        return getDescriptionForCaller(c);
    }

    #! gets the SQL that can be used to drop a constraint from the table; this can be any constraint on the table, a primary key, a foreign key constraint, or a generic constraint
    /** @par Example:
        @code{.py}
string sql = table.getDropConstraintSql("uk_mytable_name");
        @endcode

        @param cname the name of the constraint to drop
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return the SQL that can be used to drop a constraint from the table; this can be any constraint on the table, a primary key, a foreign key constraint, or a generic constraint

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw CONSTRAINT-ERROR the given constraint does not exist in the table

        @note
        - this method retrieves current constraint definitions from the database if not already loaded or defined
        - if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @see inDb() for a method that tells if the table is already in the database or not

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    string getDropConstraintSql(string cname, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getDropConstraintSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        code rmv;
        AbstractConstraint c = findDropConstraintUnlocked(cname, \rmv);

        on_success if (opt.sql_callback_executed)
            rmv();

        return AbstractDatabase::doCallback(opt, c.getDropSql(getSqlName()), AbstractDatabase::AC_Drop, "constraint", c.getName(), name);
    }

    #! gets the SQL that can be used to drop a constraint from the table if it exists, otherwise returns @ref nothing; this can be any constraint on the table, a primary key, a foreign key constraint, or a generic constraint
    /** @par Example:
        @code{.py}
*string sql = table.getDropConstraintIfExistsSql("uk_mytable_name");
        @endcode

        @param cname the name of the constraint to drop
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options
        @param cref an optional reference to an AbstractConstraint object that will return the constraint dropped

        @return the SQL that can be used to drop a constraint from the table if it exists, otherwise returns @ref nothing; this can be any constraint on the table, a primary key, a foreign key constraint, or a generic constraint

        @throw OPTION-ERROR invalid or unsupported option passed

        @note
        - this method retrieves current constraint definitions from the database if not already loaded or defined
        - if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @see inDb() for a method that tells if the table is already in the database or not

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    *string getDropConstraintIfExistsSql(string cname, *hash<auto> opt, *reference<AbstractConstraint> cref) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getDropConstraintIfExistsSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        code rmv;
        AbstractConstraint c;
        try {
            c = findDropConstraintUnlocked(cname, \rmv);
            cref = c;
        }
        catch (hash<ExceptionInfo> ex) {
            if (ex.err == "CONSTRAINT-ERROR")
                return;
            rethrow;
        }

        on_success if (opt.sql_callback_executed)
            rmv();

        return AbstractDatabase::doCallback(opt, c.getDropSql(getSqlName()), AbstractDatabase::AC_Drop, "constraint", c.getName(), name);
    }

    private AbstractConstraint findDropConstraintUnlocked(string cname, reference<code> rmv) {
        getAllConstraintsUnlocked();

        AbstractConstraint c;

        if (DataProvider::AbstractDataProvider::isEncodingInvalid(cname)) {
            # a name that is not valid in its encoding is the name of no constraint: a UTF-16 one raised
            # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        } else if (constraints && constraints.hasKey(cname)) {
            c = constraints{cname};
            rmv = sub () {
                constraints.take(cname);
                # if it's a unique constraint, remove any index with the same name; note that the
                # backing index is not always present in the index container (ex: on PostgreSQL,
                # indexes backing PKs and matched unique constraints are not stored separately), so
                # only remove it if it actually exists, otherwise Indexes::take() raises a runtime
                # type error returning no value for its declared AbstractIndex return type
                if (c instanceof AbstractUniqueConstraint && constraintsLinkedToIndexesImpl()
                    && indexes.hasKey(cname))
                    indexes.take(cname);
            };
        } else if (!primaryKey.empty() && primaryKey.getName() == cname) {
            c = primaryKey;
            rmv = sub () {
                remove self.primaryKey;
                # remove any index with the same name if it exists in the index container (see note
                # above for findDropConstraintUnlocked() unique constraint handling)
                if (constraintsLinkedToIndexesImpl() && indexes.hasKey(cname))
                    indexes.take(cname);
            };
        } else if (foreignConstraints && foreignConstraints.hasKey(cname)) {
            c = foreignConstraints{cname};
            rmv = sub () {
                foreignConstraints.take(cname);
            };
        }

        if (!c) {
            list cl = ();
            # get a list of all constraint names
            cl += constraints.keys();
            if (!primaryKey.empty())
                cl += primaryKey.getName();
            if (foreignConstraints)
                cl += foreignConstraints.keys();
            throw "CONSTRAINT-ERROR", sprintf("%s: has no constraint %s; valid constraints: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(cname), cl);
        }

        return c;
    }

    #! drops a constraint from the table; this can be any constraint on the table, a primary key, a foreign key constraint, or a generic constraint; if the table is known to be in the database already, then it is also dropped from the database immediately; otherwise it is only removed internally
    /** @par Example:
        @code{.py}
table.dropConstraint("uk_mytable_name");
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param cname the name of the constraint to drop
        @param sql an optional reference to a string to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return the constraint dropped from the table

        @throw CONSTRAINT-ERROR the given constraint does not exist in the table

        @note this method retrieves current constraint definitions from the database if not already loaded or defined

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractConstraint dropConstraint(string cname, *reference<string> sql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();

        code rmv;
        AbstractConstraint c = findDropConstraintUnlocked(cname, \rmv);

        # drop foreign constraint from table if the table already exists in the DB
        execSql(sql = c.getDropSql(getSqlName()));

        # remove from foreign constraint structure and return removed foreign constraint
        rmv();
        return c;
    }

    #! adds a trigger to the table; if the table is already known to be in the database, then it is added in the database also immediately; otherwise it is only added internally and can be created when create() is called for example
    /** @par Example:
        @code{.py}
string sql;
AbstractTrigger trig = table.addTrigger("trig_mytable", "", NOTHING, \sql);
printf("%s;\n", sql);
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param tname the name of the new trigger
        @param src the source of the trigger
        @param opt a hash of options for the new trigger; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::TriggerOptions
        @param lsql an optional reference to a list of strings to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return an AbstractTrigger object corresponding to the trigger created

        @throw TRIGGER-ERROR the table already has a trigger with the given name or invalid options were passed

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractTrigger addTrigger(string tname, string src, *hash<auto> opt, *reference lsql) {
        # the method takes SQL text from the caller (the source of a trigger), which runs on the connection: code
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
                "the source of a trigger");
        }
        l.lock();
        on_exit l.unlock();

        return getDescriptionForCaller(addTriggerUnlocked(tname, src, opt, \lsql));
    }

    #! returns a list of SQL strings that can be used to add a trigger to the table
    /** @par Example:
        @code{.py}
string sql = table.getAddTriggerSql("trig_mytable", trigger_src);
printf("%s;\n", sql);
        @endcode

        @param tname the name of the new trigger
        @param src the source of the trigger
        @param topt a hash of options for the new trigger; each driver may implement its own options; for common options, see @ref SqlUtil::AbstractTable::TriggerOptions
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return a list of SQL strings that can be used to add a trigger to the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw TRIGGER-ERROR the table already has a trigger with the given name or invalid options were passed

        @see inDb() for a method that tells if the table is already in the database or not

        @note if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    list<auto> getAddTriggerSql(string tname, string src, *hash topt, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getAddTriggerSql", True);
        }
        # the method takes SQL text from the caller (the source of a trigger), which runs on the connection: code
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
                "the source of a trigger");
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        list lsql;
        AbstractTrigger trig = addTriggerUnlockedIntern(tname, src, topt, \lsql);
        on_success if (opt.sql_callback_executed) {
            # store trigger in trigger container
            if (!triggers)
                triggers @= new Triggers();

            triggers.add(tname, trig);
            manual = True;
        }
        return AbstractDatabase::doCallback(opt, lsql, AbstractDatabase::AC_Add, "trigger", tname, getSqlName());
    }

    private AbstractTrigger addTriggerUnlocked(string tname, string src, *hash<auto> opt, *reference lsql) {
        AbstractTrigger trig = addTriggerUnlockedIntern(tname, src, opt, \lsql);
        execSql(lsql);

        # store trigger in trigger container
        if (!triggers)
            triggers @= new Triggers();

        triggers.add(tname, trig);

        # return the new trigger
        return trig;
    }

    private AbstractTrigger addTriggerUnlockedIntern(string tname, string src, *hash<auto> opt, *reference lsql) {
        # load triggers if needed
        if (!manual)
            getTriggersUnlocked();

        # verify unique trigger name
        if (triggers && triggers.hasKey(tname))
            throw "TRIGGER-ERROR", sprintf("%y: already has a trigger named %y, drop the trigger before adding it", getDesc(), tname);

        # validate/process options
        validateOptionsIntern("TRIGGER-ERROR", getTriggerOptions(), \opt);

        # get the new constraint object
        AbstractTrigger trig = addTriggerImpl(tname, src, opt);

        lsql = trig.getCreateSql(getSqlName());

        # return the new trigger
        return trig;
    }

    #! drops the given trigger from the table; if the table is known to be in the database already, then it is also dropped from the database immediately; otherwise it is only removed internally
    /** @par Example:
        @code{.py}
table.dropTrigger("trig_mytable");
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param tname the name of the trigger to drop
        @param sql an optional reference to a string to retrieve the SQL used to modify the database (only executed if the table is already in the database)

        @return the trigger dropped from the table

        @throw TRIGGER-ERROR the given trigger does not exist

        @note this method retrieves all current trigger definitions from the database if none have already been defined

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractTrigger dropTrigger(string tname, *reference<string> sql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        l.lock();
        on_exit l.unlock();
        getTriggersUnlocked();
        # a name that is not valid in its encoding is the name of no trigger: a UTF-16 one raised
        # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(tname) || !triggers.hasKey(tname))
            throw "TRIGGER-ERROR", sprintf("%s: has no trigger %s; valid triggers: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(tname), triggers.keys());

        # drop trigger from table if the table already exists in the DB
        softlist<string> statements = triggers{tname}.getDropSql(getSqlName());
        execSql(statements);
        # Preserve the public string receipt while drivers return one or more SQL statements.
        sql = statements.join(";\n");

        # remove from trigger structure and return removed trigger
        return triggers.take(tname);
    }

    #! returns SQL that can be used to drop the given trigger from the table
    /** @par Example:
        @code{.py}
string sql = table.getDropTriggerSql("trig_mytable");
        @endcode

        @param tname the name of the trigger to drop
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return the SQL that can be used to drop the given trigger from the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw TRIGGER-ERROR the given trigger does not exist

        @note
        - this method retrieves all current trigger definitions from the database if none have already been defined
        - if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @see inDb() for a method that tells if the table is already in the database or not

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    list<auto> getDropTriggerSql(string tname, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getDropTriggerSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        getTriggersUnlocked();
        # a name that is not valid in its encoding is the name of no trigger: a UTF-16 one raised
        # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(tname) || !triggers.hasKey(tname))
            throw "TRIGGER-ERROR", sprintf("%s: has no trigger %s; valid triggers: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(tname), triggers.keys());

        # remove from trigger structure if sql is executed
        on_success if (opt.sql_callback_executed)
            triggers.take(tname);

        # drop trigger from table if the table already exists in the DB
        return AbstractDatabase::doCallback(opt, triggers{tname}.getDropSql(getSqlName()), AbstractDatabase::AC_Drop, "trigger", tname, getSqlName());
    }

    private getAllConstraintsUnlocked(*hash<auto> opt) {
        if (manual)
            return;

        getPrimaryKeyUnlocked();
        getForeignConstraintsUnlocked(opt);
        getConstraintsUnlocked();
    }

    private checkUniqueConstraintName(string err, string cname) {
        getAllConstraintsUnlocked();
        if (foreignConstraints.hasKey(cname))
            throw err, sprintf("%y: already has a foreign constraint named %y with columns: %y", name, cname,
                foreignConstraints{cname}.columns.keys());

        if (constraints.hasKey(cname))
            throw err, sprintf("%y: already has a constraint named %y", name, cname);

        if (!primaryKey.empty() && primaryKey.getName() == cname)
            throw err, sprintf("%y: already has a primary key constraint named %y with columns: %y", name, cname,
                primaryKey.keys());
    }

    private checkUniqueConstraintNameValidateOptions(string err, string cname, hash<auto> ropt, reference<hash> opt) {
        checkUniqueConstraintName(err, cname);
        # validate options
        validateOptionsIntern(err, ropt, \opt);
    }

    # Build identity columns through the same factory for setup, add and modify.
    private AbstractColumn makeColumn(string cname, hash<auto> opt, bool nullable) {
        validateColumnOptions(cname, \opt, nullable);
        if (!opt.identity) {
            if (exists opt.identity_start || exists opt.identity_increment || exists opt.identity_generation) {
                throw "COLUMN-ERROR", sprintf("column %y: identity options require identity", cname);
            }
            return addColumnImpl(cname, opt, nullable);
        }
        string driver = getDriverOptionKeys()[0];
        if (exists opt.default_value && opt.default_value !== NULL) {
            throw "COLUMN-ERROR", sprintf("identity column %y cannot also have a default", cname);
        }
        if (!inlist(driver, ("pgsql", "oracle", "mysql", "freetds", "firebird", "sqlite3"))) {
            throw "UNSUPPORTED", sprintf("driver %y does not support identity columns", driver);
        }
        if (!inlist(opt.qore_type, (Type::Int, Type::Number)) || opt.scale) {
            throw "COLUMN-ERROR", sprintf("identity column %y requires an integral column type", cname);
        }
        if (driver == "mysql") {
            opt.auto_increment = True;
        }
        if (driver == "sqlite3") {
            opt.native_type = "integer";
        }
        AbstractColumn c = addColumnImpl(cname, opt, False);
        c.setIdentity(driver, opt.identity_start ?? 1, opt.identity_increment ?? 1,
            opt.identity_generation ?? "by default");
        return c;
    }

    #! validates column options
    private validateColumnOptions(string cname, reference<hash> opt, bool nullable) {
        hash copt = getColumnDescOptions();
        # the column name as an error writes it: a name that is not valid in its encoding is described (qore#9006)
        string col = DataProvider::AbstractDataProvider::getErrorName(cname);

        # check valid options and option value types
        validateOptionsIntern("COLUMN-ERROR", copt, \opt, sprintf("%s.%s",
            DataProvider::AbstractDataProvider::isEncodingInvalid(name)
                ? DataProvider::AbstractDataProvider::getErrorName(name)
                : name,
            cname.isEncodingValid() ? cname : "(a name that is not valid in its encoding)"));

        # the native type and the native default value are written into the DDL as they are: code whose sandbox
        # refuses SQL text gives them only as a type name and a literal or a function without arguments (qore#9135)
        if (!library_description && !SandboxManager::isCallerRawSqlAllowed()) {
            *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
            string drv = getDriverOptionKeys()[0];
            if (exists opt.native_type) {
                sqlutil_check_caller_sql_fragment(caller, "native_type", opt.native_type, drv,
                    sprintf("the native type %y of column %y", opt.native_type, cname));
            }
            if (opt.default_value_native && exists opt.default_value) {
                sqlutil_check_caller_sql_fragment(caller, "default_value_native", opt.default_value, drv,
                    sprintf("the native default value %y of column %y", opt.default_value, cname));
            }
        }

        hash otm = getTypeMapImpl();
        # the description of the native type: none when the type is not in the map, which is checked below
        *hash<auto> th;

        # a native type that is not valid in its encoding is in no type map, and it cannot be written into the SQL;
        # looking it up would raise ENCODING-CONVERSION-ERROR for a UTF-16 string with a lone surrogate (qore#9006)
        if (DataProvider::AbstractDataProvider::isEncodingInvalid(opt.native_type)) {
            throw "COLUMN-ERROR", sprintf("%s column %s: the native type is not valid in its encoding (valid values: "
                "%y)", getDesc(), col, otm.keys());
        }

        # first try to handle non-registered type (like eg. Oracle's objects)
        if (opt.native_type && !otm.hasKey(opt.native_type) && !opt.qore_type) {
            opt.qore_type = "any";
        } else {
            # issue #4400: handle "or nothing" types
            # a qore type that is not valid in its encoding cannot be changed; it is refused below
            if (opt.qore_type && !DataProvider::AbstractDataProvider::isEncodingInvalid(opt.qore_type)
                    && opt.qore_type[0] == "*") {
                if (!exists opt.notnull) {
                    opt.notnull = False;
                }
                splice opt.qore_type, 0, 1;
            }
            # get native_type from registered maps
            if (!opt.native_type) {
                hash<auto> qtm = getQoreTypeMapImpl();
                # a qore type that is not valid in its encoding is in no type map; looking it up would raise
                # ENCODING-CONVERSION-ERROR for a UTF-16 string with a lone surrogate (qore#9006)
                if (!DataProvider::AbstractDataProvider::isEncodingInvalid(opt.qore_type)) {
                    opt.native_type = qtm{opt.qore_type};
                }
                if (!opt.native_type)
                    throw "COLUMN-ERROR", sprintf("%s column %s: qore type %s cannot be mapped to a column type "
                        "(valid values: %y)", getDesc(), col,
                        DataProvider::AbstractDataProvider::getErrorValue(opt.qore_type), qtm.keys());
            }

            # get native type description
            th = otm{opt.native_type};
            if (!th) {
                throw "COLUMN-ERROR", sprintf("%s column %s: native type %s mapped from qore type %s is not "
                    "registered in the native type map (valid values: %y)", getDesc(), col,
                    DataProvider::AbstractDataProvider::getErrorValue(opt.native_type),
                    DataProvider::AbstractDataProvider::getErrorValue(opt.qore_type), otm.keys());
            }

            # reset qore type from native type
            opt.qore_type = th.qore;
            opt.local_def = th;
        }

        if (exists opt.size) {
            if (!th.size)
                throw "COLUMN-ERROR", sprintf("%s column %s: size %s given but type %s does not take a size "
                    "attribute", getDesc(), col, DataProvider::AbstractDataProvider::getErrorValue(opt.size),
                    DataProvider::AbstractDataProvider::getErrorValue(opt.native_type));
            if (th.size_range && (opt.size < th.size_range[0] || opt.size > th.size_range[1]))
                throw "COLUMN-ERROR", sprintf("%s column %s: size %s is not valid for type %s; must be between %d "
                    "and %d inclusive", getDesc(), col, DataProvider::AbstractDataProvider::getErrorValue(opt.size),
                    DataProvider::AbstractDataProvider::getErrorValue(opt.native_type), th.size_range[0],
                    th.size_range[1]);
        } else {
            if (th.default_size) {
                opt.size = th.default_size;
            } else {
                if (th.size == SZ_MAND) {
                    throw "COLUMN-ERROR", sprintf("%s column %s: type %s requires a size argument but none was supplied "
                        "(options: %s)", getDesc(), col,
                        DataProvider::AbstractDataProvider::getErrorValue(opt.native_type),
                        DataProvider::AbstractDataProvider::getErrorValue(opt));
                }
                opt.size = 0;
            }
        }

        if (th.size == SZ_NUM) {
            opt.precision = opt.size;
            opt.size = 0;
            if (exists opt.scale) {
                if (th.scale_range && (opt.scale < th.scale_range[0] || opt.scale > th.scale_range[1]))
                    throw "COLUMN-ERROR", sprintf("%s column %s: scale %s is not valid for type %s; must be between "
                        "%d and %d inclusive", getDesc(), col,
                        DataProvider::AbstractDataProvider::getErrorValue(opt.scale),
                        DataProvider::AbstractDataProvider::getErrorValue(opt.native_type), th.scale_range[0],
                        th.scale_range[1]);
            } else {
                opt.scale = th.default_scale ?? 0;
            }
        } else if (opt.scale) {
            throw "COLUMN-ERROR", sprintf("%s column %s: scale %s is not valid for type %s; it is not a numeric type",
                getDesc(), col, DataProvider::AbstractDataProvider::getErrorValue(opt.scale),
                DataProvider::AbstractDataProvider::getErrorValue(opt.native_type));
        } else {
            opt.precision = opt.scale = 0;
        }

        # check type of default value (must match column type)
        if (exists opt.default_value && !opt.default_value_native) {
            checkValue(cname, "default_value", \opt.default_value, opt.qore_type);
            opt.default_value = getSqlValue(opt.default_value);
        }
    }

    #! drops a column from the table
    /** @par Example:
        @code{.py}
table.dropColumn("notes_2");
        @endcode

        In case the table is already in the database, this method commits the transaction on success and rolls back the transaction if there's an error.

        @param cname the name of the column to drop
        @param lsql an optional reference to a list of strings to retrieve the SQL used to modify the table (only executed if the table is already in the database)

        @return the AbstractColumn object representing the column dropped from the table

        @throw COLUMN-ERROR the named column is not present in the table

        @note this method retrieves the table definition from the database if none has already been defined

        @see inDb() for a method that tells if the table is already in the database or not
    */
    AbstractColumn dropColumn(string cname, *reference lsql) {
        # the method gives a description object of the table (a key, a constraint, an index, a column or a trigger that
        # it adds, renames or drops, which shares the column objects of the table), which the SQL of the table is
        # written from: code that changed them would write SQL text of its own on the connection, so code restricted
        # from database access gets them only from a table that it created, as it gets the connection (getDatasource());
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # preserve the pre-existing callerMayUseConnection() guard from getDropAllConstraintsAndIndexesOnColumnSql()
        # before calling the unlocked helper (qore#8777)
        checkCallerMayChangeObject("dropColumn", True);

        bool ddl_executed = False;
        code sc = sub (string str) {
            ddl_executed = True;
            ds.execRaw(str);
        };
        hash<auto> opt = {
            "sql_callback": sc,
            "sql_callback_executed": True,
        };
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();
        getColumnsUnlocked();
        checkColumnNameEncoding("COLUMN-ERROR", cname);
        if (!columns.hasKey(cname))
            throw "COLUMN-ERROR", sprintf("%s column %y: no such column (valid columns: %y)", getDesc(), cname,
                columns.keys());

        # load all dependency containers before staging removals so lazy loading cannot perturb the snapshot
        getAllConstraintsUnlocked();
        getIndexesUnlocked();

        # snapshot original containers (exact identities and key order; Qore hashes are copy-on-write)
        *AbstractPrimaryKey saved_pk;
        if (exists primaryKey) {
            saved_pk @= primaryKey;
        }
        *Constraints saved_constraints;
        if (exists constraints) {
            saved_constraints @= constraints;
            constraints @= new Constraints(saved_constraints.getHash());
        }
        *ForeignConstraints saved_fks;
        if (exists foreignConstraints) {
            saved_fks @= foreignConstraints;
            foreignConstraints @= new ForeignConstraints(saved_fks.getHash());
        }
        *Indexes saved_indexes;
        if (exists indexes) {
            saved_indexes @= indexes;
            indexes @= new Indexes(saved_indexes.getHash());
        }

        if (!inDb) {
            delete opt.sql_callback;
        }

        bool ddl_transactional = inDb && partitionDdlIsTransactionalImpl()
            && !(ds instanceof Datasource && cast<Datasource>(ds).getAutoCommit());
        bool commit_attempted = False;
        bool committed = False;

        try {
            # collect and (if inDb) execute dependent drops once via sc; linked-index deduplication runs verbatim
            # on the staging containers
            list<auto> dep_sql = getDropAllConstraintsAndIndexesOnColumnSqlUnlocked(cname, opt);
            softlist<string> col_sql = columns{cname}.getDropSql(getSqlName());
            list<auto> full_sql = dep_sql + col_sql;

            # assign lsql before commit so a reference assignment error rolls back cleanly under the same owner
            lsql = full_sql;

            if (inDb) {
                # execute only the column drop SQL once (dependent statements were already executed by sc)
                foreach string stmt in (col_sql) {
                    ddl_executed = True;
                    ds.execRaw(stmt);
                }
                commit_attempted = True;
                ds.commit();
                committed = True;
            } else {
                manual = True;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (!committed) {
                if (inDb && ddl_executed && !commit_attempted) {
                    bool rollback_ok = False;
                    try {
                        ds.rollback();
                        rollback_ok = True;
                    } catch (hash<ExceptionInfo> rex) {
                        # rollback failed; treat database state as unknown below and rethrow original error
                    }
                    if (rollback_ok && ddl_transactional) {
                        restoreDropColumnMetadataUnlocked(saved_pk, saved_constraints, saved_fks, saved_indexes);
                    } else if (!manual) {
                        invalidateDropColumnMetadataUnlocked();
                    } else {
                        restoreDropColumnMetadataUnlocked(saved_pk, saved_constraints, saved_fks, saved_indexes);
                    }
                } else if (inDb && commit_attempted) {
                    # ambiguous commit outcome: invalidate database-derived cache so the next access reloads from DB
                    if (!manual) {
                        invalidateDropColumnMetadataUnlocked();
                    } else {
                        restoreDropColumnMetadataUnlocked(saved_pk, saved_constraints, saved_fks, saved_indexes);
                    }
                } else {
                    # offline or failure before any DDL ran: restore exact original metadata
                    restoreDropColumnMetadataUnlocked(saved_pk, saved_constraints, saved_fks, saved_indexes);
                }
            }
            rethrow;
        }

        return columns.take(cname);
    }

    private:internal restoreDropColumnMetadataUnlocked(*AbstractPrimaryKey saved_pk, *Constraints saved_constraints,
            *ForeignConstraints saved_fks, *Indexes saved_indexes) {
        if (exists saved_pk) {
            primaryKey @= saved_pk;
        } else {
            remove primaryKey;
        }
        if (exists saved_constraints) {
            constraints @= saved_constraints;
        } else {
            remove constraints;
        }
        if (exists saved_fks) {
            foreignConstraints @= saved_fks;
        } else {
            remove foreignConstraints;
        }
        if (exists saved_indexes) {
            indexes @= saved_indexes;
        } else {
            remove indexes;
        }
    }

    private:internal invalidateDropColumnMetadataUnlocked() {
        # detach database-derived metadata without deleting containers that callers may still hold references to
        remove upsert_key_casts;
        has_check_description = False;
        remove columns;
        remove primaryKey;
        remove foreignConstraints;
        remove constraints;
        remove indexes;
        remove triggers;
        remove partitionStrategy;
        remove partitions;
        partitionStrategyLoaded = False;
        partitionsLoaded = False;
        clearImpl();
    }

    #! returns the SQL that can be used to drop a column from the table
    /** @par Example:
        @code{.py}
string sql = table.getDropColumnSql("notes_2");
        @endcode

        @param cname the name of the column to drop
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return the SQL that can be used to drop a column from the table

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw COLUMN-ERROR the named column is not present in the table

        @note
        - this method retrieves the column definitions from the database if none have already been defined
        - if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for more information)

        @see inDb() for a method that tells if the table is already in the database or not

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    list<auto> getDropColumnSql(string cname, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getDropColumnSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);

        l.lock();
        on_exit l.unlock();
        getColumnsUnlocked();
        checkColumnNameEncoding("COLUMN-ERROR", cname);
        if (!columns.hasKey(cname))
            throw "COLUMN-ERROR", sprintf("%s column %y: no such column (valid columns: %y)", getDesc(), cname, columns.keys());

        on_success if (opt.sql_callback_executed)
            columns.take(cname);

        list lst = ();
        lst += getDropAllConstraintsAndIndexesOnColumnSqlUnlocked(cname, opt);
        lst += AbstractDatabase::doCallback(opt, columns{cname}.getDropSql(getSqlName()), AbstractDatabase::AC_Drop, "column", cname, name);
        return lst;
    }

    #! inserts a row into the table; the transaction is committed if successful, if an error occurs, it is rolled back
    /** @par Example:
        @code{.py}
table.insertCommit(row);
        @endcode

        @param row a hash representing the row to insert; hash values can also be set with @ref sql_iop_funcs to insert values based on SQL operations to be used directly in the insert statement

        @return in case the \c "returning" \c AbstractTable::InsertOptions "insert option" is used, a hash of return values is returned, otherwise @ref nothing is returned

        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
    */
    *hash<auto> insertCommit(hash<auto> row) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertIntern(row);
    }

    #! @ref SqlUtil::AbstractTable::insertCommit() variant
    /**
        @param row a hash representing the row to insert; hash values can also be set with @ref sql_iop_funcs to insert values based on SQL operations to be used directly in the insert statement
        @param sql an optional reference to a string to return the SQL generated for the insert statement
    */
    *hash<auto> insertCommit(hash<auto> row, reference<string> sql) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertIntern(row, \sql);
    }

    #! @ref SqlUtil::AbstractTable::insertCommit() variant
    /**
        @param row a hash representing the row to insert; hash values can also be set with @ref sql_iop_funcs to insert values based on SQL operations to be used directly in the insert statement
        @param opt optional insert options; see @ref AbstractTable::InsertOptions for more info
    */
    *hash<auto> insertCommit(hash<auto> row, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertIntern(row, NOTHING, opt);
    }

    #! @ref SqlUtil::AbstractTable::insertCommit() variant
    /**
        @param row a hash representing the row to insert; hash values can also be set with @ref sql_iop_funcs to insert values based on SQL operations to be used directly in the insert statement
        @param sql an optional reference to a string to return the SQL generated for the insert statement
        @param opt optional insert options; see @ref AbstractTable::InsertOptions for more info
    */
    *hash<auto> insertCommit(hash<auto> row, reference<string> sql, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertIntern(row, \sql, opt);
    }

    #! inserts a row into the table without any transaction management; a transaction will be in progress after this method is successfully executed
    /** @par Example:
        @code{.py}
table.insert(row);
        @endcode

        @param row a hash representing the row to insert; hash values can also be set with @ref sql_iop_funcs to insert values based on SQL operations to be used directly in the insert statement

        @return in case the \c "returning" \c AbstractTable::InsertOptions "insert option" is used, a hash of return values is returned, otherwise @ref nothing is returned

        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
    */
    *hash<auto> insert(hash<auto> row) {
        return insertIntern(row);
    }

    #! @ref SqlUtil::AbstractTable::insert() variant
    /**
        @param row a hash representing the row to insert; hash values can also be set with @ref sql_iop_funcs to insert values based on SQL operations to be used directly in the insert statement
        @param sql an optional reference to a string to return the SQL generated for the insert statement
    */
    *hash<auto> insert(hash<auto> row, reference<string> sql) {
        return insertIntern(row, \sql);
    }

    #! @ref SqlUtil::AbstractTable::insert() variant
    /**
        @param row a hash representing the row to insert; hash values can also be set with @ref sql_iop_funcs to insert values based on SQL operations to be used directly in the insert statement
        @param opt optional insert options; see @ref AbstractTable::InsertOptions for more info
    */
    *hash<auto> insert(hash<auto> row, hash<auto> opt) {
        return insertIntern(row, NOTHING, opt);
    }

    #! @ref SqlUtil::AbstractTable::insert() variant
    /**
        @param row a hash representing the row to insert; hash values can also be set with @ref sql_iop_funcs to insert values based on SQL operations to be used directly in the insert statement
        @param sql an optional reference to a string to return the SQL generated for the insert statement
        @param opt optional insert options; see @ref AbstractTable::InsertOptions for more info
    */
    *hash<auto> insert(hash<auto> row, reference<string> sql, hash<auto> opt) {
        return insertIntern(row, \sql, opt);
    }

    #! Returns the values that an insert of the given row binds, in the order of the placeholders of its SQL
    /** The SQL of an insert of a row with the same columns and @ref sql_iop_funcs, such as the SQL that
        @ref SqlUtil::AbstractTable::insert() "insert()" gives in its \c sql reference, has the placeholders of these
        values, so a statement prepared with that SQL inserts another such row with these values as its arguments.

        An insert operator binds its argument when the database takes it as a value, such as the sequence name of
        @ref SqlUtil::iop_seq() "iop_seq()" on PostgreSQL (\c "nextval(%v)"), and binds nothing when the database
        takes it in the SQL, such as the same operator on Oracle (\c "seq.nextval").

        @param row a hash representing the row to insert, as given to @ref SqlUtil::AbstractTable::insert() "insert()"
        @param bulk @ref True "True" when the caller already knows \a row is a hash-of-lists block (internal, used by
        @ref BulkSqlUtil::BulkInsertOperation "BulkInsertOperation" and
        @ref TableMapper::InboundTableMapper "InboundTableMapper"; since %SqlUtil 3.43)

        @return the values bound to the placeholders of the insert's SQL, in their order; the output placeholders
        of a \c "returning" option follow them

        @throw INSERT-OPERATOR-ERROR an unknown insert operator or an invalid argument to one was given

        @since SqlUtil 3.11
    */
    list<auto> getInsertArgs(hash<auto> row, bool bulk = False) {
        return getInsertSqlAndArgs(row, bulk).args;
    }

    #! Inserts a row or a hash-of-lists row batch without transaction management
    /** This method is a generic bulk insert hook. The default implementation delegates to
        @ref SqlUtil::AbstractTable::insert() so all drivers support it; driver-specific
        subclasses can override it with higher-throughput implementations.

        @param data a hash representing one row or a row batch; for a row batch, hash values are lists
        where each list entry provides one row value for the corresponding column
        @param opt optional insert options; see @ref AbstractTable::InsertOptions for more info

        @return the number of rows inserted

        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted

        @since SqlUtil 3.0.0
    */
    int bulkInsert(hash<auto> data, *hash<auto> opt) {
        int rows = 1;
        foreach auto val in (data.iterator()) {
            if (val.typeCode() == NT_LIST) {
                rows = val.size();
                break;
            }
        }
        if (!rows) {
            return 0;
        }

        if (opt) {
            insert(data, opt);
        } else {
            insert(data);
        }
        return rows;
    }

    #! Inserts a row and returns the result and also the SQL used
    /** @param row a hash representing the row to insert; hash values can also be set with @ref sql_iop_funcs to insert
        values based on SQL operations to be used directly in the insert statement
        @param opt optional insert options; see @ref AbstractTable::InsertOptions for more info

        @return a hash giving the result of the operation and the SQL used for it; the \c result key is assigned to
        the integer number of rows inserted

        @since SqlUtil 1.7
    */
    hash<SqlResultInfo> insertWithInfo(hash<auto> row, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = insertIntern(row, \rv.sql, opt, \rv.args);
        return rv;
    }

    #! A legacy wrapper for @ref SqlUtil::AbstractTable::insert()
    deprecated *hash<auto> insertNoCommit(hash<auto> row, *reference<string> sql, *hash<auto> opt) {
        return insertIntern(row, \sql, opt);
    }

    #! A legacy wrapper for @ref SqlUtil::AbstractTable::insert()
    deprecated *hash<auto> insertNoCommit(hash<auto> row, hash<auto> opt) {
        return insertIntern(row, NOTHING, opt);
    }

    private *hash<auto> insertIntern(hash<auto> row, *reference<string> sql, *hash<auto> opt,
            *reference<softlist<auto>> args) {
        # check data callback options if any
        validateOptionsIntern("OPTION-ERROR", getInsertOptions(), \opt);

        hash<auto> ia = getInsertSqlAndArgs(row, boolean(opt.bulk));
        sql = ia.sql;
        list<auto> exec_args = ia.args;
        args = exec_args;

        # check for a bulk insert in case the driver does not support array binding, or does not bind the row as arrays
        # (ia.row_by_row, given by the driver's getInsertSqlAndArgs(); issue #6695)
        if (ia.row_by_row || !hasArrayBind()) {
            int size = 0;
            foreach auto arg in (exec_args) {
                if (arg.typeCode() == NT_LIST) {
                    size = arg.size();
                    break;
                }
            }
            if (size) {
                hash<auto> rv;
                for (int i = 0; i < size; ++i) {
                    # get arg list for row
                    list<auto> targs = map $1.typeCode() == NT_LIST ? $1[i] : $1, exec_args;
                    if (opt.returning) {
                        if (!rv) {
                            hash<auto> h = doReturningImpl(opt, \sql, targs);
                            map rv{$1.key} += ($1.value,), h.pairIterator();
                        } else {
                            # the SQL made by doReturningImpl() for the first row
                            *hash<auto> h = execReturningImpl(opt, sql, targs);
                            map rv{$1.key} += $1.value, h.pairIterator();
                        }
                    } else {
                        execData(opt, sql, targs);
                    }
                }
                return rv;
            }
        }

        if (opt.returning)
            return doReturningImpl(opt, \sql, exec_args);

        execData(opt, sql, exec_args);
    }

    #! Returns the SQL of an insert of the given row and the values that it binds, in the order of its placeholders
    /** The one place where an insert's SQL and arguments are made, so that the arguments that
        @ref getInsertArgs() gives are those of the SQL that @ref insert() runs; a driver that makes another SQL for
        some rows (PostgreSQL's \c UNNEST insert of a hash of lists) overrides it

        @return a hash with \c sql: the SQL, and \c args: the values bound to its placeholders, in their order; a
        driver that binds arrays sets \c row_by_row to @ref True "True" for a row of list values that it cannot bind as
        arrays, which is then inserted row by row (issue #6695)
    */
    private hash<auto> getInsertSqlAndArgs(hash<auto> row, bool bulk = False) {
        delete bulk;
        # issue #3352: do not execute runtime DML while holding the lock
        if (!columns) {
            l.lock();
            on_exit l.unlock();

            getColumnsUnlocked();
        } else {
            prepareCatalogName();
        }
        foreach string k in (keys row) {
            if (!columns.hasKey(k))
                throw "COLUMN-ERROR", sprintf("%s column %s is not a valid column (valid columns: %y)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(k), columns.keys());
        }
        hash vh = getPlaceholdersAndValues(row);

        string sql = sprintf("insert into %s (", getSqlName());
        sql += (foldl $1 + "," + $2, (map getColumnSqlName($1), keys row));
        sql += ") values (";
        sql += (foldl $1 + "," + $2, vh.placeholders);
        sql += ")";
        return {"sql": sql, "args": vh.values ?? ()};
    }

    #! Returns the placeholder of a value written to the given column by an insert, an update or an upsert
    /** The default implementation returns \c "%v"; a driver whose database needs a cast for the value of a column
        bound as the type of its Qore value overrides it (ex: PostgreSQL's \c json and \c jsonb columns, given a
        string)

        @param column the name of the column

        @return the placeholder for the value of the column in SQL

        @since %SqlUtil 3.11.0
    */
    private string getColumnValuePlaceholder(string column) {
        return "%v";
    }

    #! Returns the placeholder of a value that a key column is compared with, in find() and in an upsert
    /** The default implementation returns \c "%v"; a driver whose database does not compare a string with the type of a
        column by itself overrides it (ex: PostgreSQL's \c uuid)

        @param column the name of the column

        @return the placeholder for the value in SQL

        @since %SqlUtil 3.37
    */
    private string getKeyValuePlaceholder(string column) {
        return "%v";
    }

    private hash<auto> getPlaceholdersAndValues(hash<auto> row) {
        hash<auto> im;
        # placeholder list
        list phl = ();
        # value list
        list vl = ();
        # the values as they are bound, in the order of the columns
        list<auto> bind_values = getRowBindArgs(row);
        int pos = -1;

        HashIterator i(row);
        while (i.next()) {
            ++pos;
            string key = i.getKey();
            auto v = i.getValue();
            string ph = getColumnValuePlaceholder(key);
            if (v.typeCode() == NT_LIST)
                v = v[0];
            if (v."_iop".typeCode() == NT_STRING) {
                string iop = v."_iop";
                # the name of a sequence is written into the SQL, or read by the database as a name: code whose
                # sandbox refuses SQL text gives only a name, with an optional schema (qore#9135); the row is always
                # the caller's data, and the immediate caller here can be a driver module that overrides the insert,
                # so no caller is exempt; the name is checked before the operator, also on a database without it
                if ((iop == IOP_SEQ || iop == IOP_SEQ_CURRVAL) && !SandboxManager::isCallerRawSqlAllowed()) {
                    sqlutil_check_caller_sql_fragment(NOTHING, "sql_name", v.arg, NOTHING,
                        sprintf("the sequence name %y of insert operator %y for column %y", v.arg, iop, key));
                }
                if (!exists im)
                    im = getInsertOperatorMap();
                # an operator that is not valid in its encoding is no operator: a UTF-16 one raised
                # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
                *hash cmd = DataProvider::AbstractDataProvider::isEncodingInvalid(iop) ? NOTHING : im{iop};
                if (!cmd)
                    throw "INSERT-OPERATOR-ERROR", sprintf("%s: unknown insert operator %s: expecting one of: %y",
                        getDesc(), DataProvider::AbstractDataProvider::getErrorName(iop), im.keys());
                v = v.arg;
                if (cmd.arg) {
                    string at = v.type();
                    switch (cmd.arg) {
                        default: {
                            if (at != cmd.arg)
                                throw "INSERT-OPERATOR-ERROR", sprintf("%s: invalid argument to insert operator %y; got type %y, expecting %y", getDesc(), iop, at, cmd.arg);
                        }
                    }
                }

                if (cmd.immediate) {
                    # make sure only identifiers are given to the operator's code, as the SQL that it returns from
                    # the argument is inserted directly into the query; the value must match the allowed characters
                    # as a whole; a string that is not valid in its encoding, which cannot be matched, is refused first
                    if ((v.typeCode() == NT_STRING && !v.isEncodingValid()) || v !~ /\A[A-Za-z\._0-9]*\z/) {
                        # a value that is not valid in its encoding is not given in the message (qore#6553)
                        throw "INSERT-OPERATOR-ERROR", sprintf("%s: immediate value to insert operator %y is %s which "
                            "contains illegal characters", getDesc(), iop, v.typeCode() == NT_STRING && !v.isEncodingValid()
                                ? sprintf("a string of %d bytes not valid in its encoding", v.size())
                                : sprintf("%y", v));
                    }
                    phl += cmd.code ? cmd.code(key, v) : v;
                    continue;
                }
                if (cmd.code)
                    v = cmd.code(key, v);
                if (cmd.placeholder)
                    ph = cmd.placeholder;
                phl += ph;
                push vl, v;
                continue;
            }
            phl += ph;
            push vl, bind_values[pos];
        }

        return (
            "placeholders": phl,
            "values": vl,
        );
    }

    #! returns @ref True "True" if the current database driver supports the \c "returning" clause in insert statements, @ref False "False" if not
    /** @return @ref True "True" if the current database driver supports the \c "returning" clause in insert statements, @ref False "False" if not
        @since %SqlUtil 1.3
    */
    bool hasReturning() {
        return hasReturningImpl();
    }

    #! inserts rows into a table based on a select statement from another table (which must be using the same datasource as the current table); the transaction is committed if successful, if an error occurs, it is rolled back
    /** @par Example:
        @code{.py}
int rows = table.insertFromSelectCommit(("id", "name", "created"), source_table, (("columns": ("id", "name", "created"), "where": ("type": "CUSTOMER"))));
        @endcode

        @param cols the list of column names to use to insert in the current table
        @param source the source table for the select statement; it must use the exact same datasource object as the
        current target table
        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for
        information about this argument; for a recursive query, see @ref select_option_recursive_insert_create
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more inf

        @return the number of rows inserted

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR unknown or invalid column in insert list
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive and
        @ref select_option_recursive_insert_create)

        @note this method does not take insert options because it is executed entirely in the database server; use insertFromIterator() or insertFromIteratorCommit() to insert arbitrary data with insert options
    */
    int insertFromSelectCommit(list cols, AbstractTable source, hash<auto> sh, reference<string> sql, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertFromSelectIntern(cols, source, sh, \sql, opt);
    }

    #! @ref SqlUtil::AbstractTable::insertFromSelectCommit() variant
    int insertFromSelectCommit(list cols, AbstractTable source) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertFromSelectIntern(cols, source);
    }

    #! @ref SqlUtil::AbstractTable::insertFromSelectCommit() variant
    int insertFromSelectCommit(list cols, AbstractTable source, hash<auto> sh) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertFromSelectIntern(cols, source, sh);
    }

    #! @ref SqlUtil::AbstractTable::insertFromSelectCommit() variant
    int insertFromSelectCommit(list cols, AbstractTable source, hash<auto> sh, reference<string> sql) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertFromSelectIntern(cols, source, sh, \sql);
    }

    #! @ref SqlUtil::AbstractTable::insertFromSelectCommit() variant
    int insertFromSelectCommit(list cols, AbstractTable source, hash<auto> sh, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertFromSelectIntern(cols, source, sh, NOTHING, opt);
    }

    #! inserts rows into a table based on a select statement from another table (which must be using the same datasource as the current table); a transaction will be in progress after this method is successfully executed
    /** @par Example:
        @code{.py}
int rows = table.insertFromSelect(("id", "name", "created"), source_table, (("columns": ("id", "name", "created"), "where": ("type": "CUSTOMER"))));
        @endcode

        @param cols the list of column names to use to insert in the current table
        @param source the source table for the select statement; it must use the exact same datasource object as the
        current target table
        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for
        information about this argument; for a recursive query, see @ref select_option_recursive_insert_create
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more inf

        @return the number of rows inserted

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR unknown or invalid column in insert list
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive and
        @ref select_option_recursive_insert_create)

        @note this method does not take insert options because it is executed entirely in the database server; use insertFromIterator() or insertFromIteratorCommit() to insert arbitrary data with insert options
    */
    int insertFromSelect(list cols, AbstractTable source, hash<auto> sh, reference<string> sql, hash<auto> opt) {
        return insertFromSelectIntern(cols, source, sh, \sql, opt);
    }

    #! @ref SqlUtil::AbstractTable::insertFromSelectCommit() variant
    int insertFromSelect(list cols, AbstractTable source) {
        return insertFromSelectIntern(cols, source);
    }

    #! @ref SqlUtil::AbstractTable::insertFromSelectCommit() variant
    int insertFromSelect(list cols, AbstractTable source, hash<auto> sh) {
        return insertFromSelectIntern(cols, source, sh);
    }

    #! @ref SqlUtil::AbstractTable::insertFromSelectCommit() variant
    int insertFromSelect(list cols, AbstractTable source, hash<auto> sh, reference<string> sql) {
        return insertFromSelectIntern(cols, source, sh, \sql);
    }

    #! @ref SqlUtil::AbstractTable::insertFromSelectCommit() variant
    int insertFromSelect(list cols, AbstractTable source, hash<auto> sh, hash<auto> opt) {
        return insertFromSelectIntern(cols, source, sh, NOTHING, opt);
    }

    #! inserts rows into a table based on a select statement from another table (which must be using the same datasource as the current table)
    /**
        @param cols the list of column names to use to insert in the current table
        @param source the source table for the select statement
        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument; for a recursive
        query, see @ref select_option_recursive_insert_create
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return a hash giving the result of the operation and the SQL used for it; the \c result key will hold the
        integer number of rows inserted

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR unknown column, duplicate target column, or a reliably detectable source/target
        projection cardinality mismatch
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR invalid select option or select statement
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive and
        @ref select_option_recursive_insert_create)

        @since SqlUtil 1.7
    */
    hash<SqlResultInfo> insertFromSelectWithInfo(list<auto> cols, AbstractTable source, hash<auto> select_hash,
            *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = insertFromSelectIntern(cols, source, select_hash, \rv.sql, opt, \rv.args);
        return rv;
    }

    #! A legacy @ref SqlUtil::AbstractTable::insertFromSelect() wrapper
    deprecated int insertFromSelectNoCommit(list cols, AbstractTable source, *hash<auto> sh, *reference<string> sql,
            *hash<auto> opt) {
        return insertFromSelectIntern(cols, source, sh, \sql, opt);
    }

    #! returns insert-select SQL and bind arguments without executing the statement
    /** @par Example:
        @code{.py}
list<auto> args;
string sql = target.getInsertFromSelectSql(("id", "name"), source,
    {"columns": ("customer_id", "customer_name"), "where": {"active": True}}, \args);
        @endcode

        @param cols the ordered target column names
        @param source the source table; it must use the exact same datasource object as the target table
        @param select_hash source select options; see @ref select_option_hash, and
        @ref select_option_recursive_insert_create for a recursive query
        @param args an optional reference receiving the ordered bind arguments
        @param opt optional SQL data operation options used while resolving the structured source select; see
        @ref AbstractTable::SqlDataCallbackOptions

        @return the generated insert-select SQL

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR unknown column, duplicate target column, or a reliably detectable source/target
        projection cardinality mismatch
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR invalid select option or select statement
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive and
        @ref select_option_recursive_insert_create)

        @since SqlUtil 3.0.0
    */
    string getInsertFromSelectSql(list<auto> cols, AbstractTable source, *hash<auto> select_hash,
            *reference<list<auto>> args, *hash<auto> opt) {
        list<auto> bind_args;
        string rv = getInsertFromSelectSqlIntern(cols, source, select_hash, \bind_args, opt);
        args = bind_args;
        return rv;
    }

    #! returns insert-select SQL and bind arguments without executing the statement
    /** @param cols the ordered target column names
        @param source the source table; it must use the exact same datasource object as the target table
        @param select_hash source select options; see @ref select_option_hash, and
        @ref select_option_recursive_insert_create for a recursive query
        @param opt optional SQL data operation options used while resolving the structured source select; see
        @ref AbstractTable::SqlDataCallbackOptions

        @return a hash containing generated \c sql and ordered \c args values

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR unknown column, duplicate target column, or a reliably detectable source/target
        projection cardinality mismatch
        @throw DATASOURCE-ERROR source and target do not use the same datasource object
        @throw SELECT-ERROR invalid select option or select statement
        @throw RECURSIVE-QUERY-ERROR invalid recursive query (see @ref select_option_recursive and
        @ref select_option_recursive_insert_create)

        @since SqlUtil 3.0.0
    */
    hash<SqlResultInfo> getInsertFromSelectSqlWithInfo(list<auto> cols, AbstractTable source,
            *hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.sql = getInsertFromSelectSqlIntern(cols, source, select_hash, \rv.args, opt);
        return rv;
    }

    private int insertFromSelectIntern(list cols, AbstractTable source, *hash<auto> sh, *reference<string> sql,
            *hash<auto> opt, *reference<softlist<auto>> args) {
        list<auto> bind_args;
        string statement = getInsertFromSelectSqlIntern(cols, source, sh, \bind_args, opt);
        sql = statement;
        args = bind_args;
        return execData(opt, statement, bind_args);
    }

    private string getInsertFromSelectSqlIntern(list<auto> cols, AbstractTable source, *hash<auto> select_hash,
            reference<list<auto>> args, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getSqlDataCallbackOptions(), \opt);
        # the policy of the caller for a table object first, as for the other uses of table objects (qore#8947)
        getSubtableFromObject(source);
        validateSetOperationDatasource(source, "insert-select");

        # issue #3352: do not execute runtime DML while holding the lock
        if (!columns) {
            l.lock();
            on_exit l.unlock();

            getColumnsUnlocked();
        } else {
            prepareCatalogName();
        }

        if (!cols) {
            throw "COLUMN-ERROR", sprintf("%s: insert-select requires at least one target column", getDesc());
        }

        hash<string, bool> seen;
        foreach auto column in (cols) {
            if (column.typeCode() != NT_STRING) {
                throw "COLUMN-ERROR", sprintf("%s: insert-select target column %s has type %y; expected string",
                    getDesc(), DataProvider::AbstractDataProvider::getErrorValue(column), column.type());
            }
            # a name that is not valid in its encoding is not looked up, which raises for a UTF-16 string, and is
            # described without its bytes (qore#9006)
            if (DataProvider::AbstractDataProvider::isEncodingInvalid(column) || !columns.hasKey(column)) {
                throw "COLUMN-ERROR", sprintf("%s column %s is not a valid column (valid columns: %y)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(column), columns.keys());
            }
            if (seen{column}) {
                throw "COLUMN-ERROR", sprintf("%s: duplicate insert-select target column %y", getDesc(), column);
            }
            seen{column} = True;
        }

        validateInsertFromSelectCardinality(cols, source, select_hash);
        hash<auto> select_parts = getSetOperationSelectSqlParts(source, select_hash, \args, opt, "insert-select");
        string insert_sql = sprintf("insert into %s (%s)", getSqlName(),
            (foldl $1 + "," + $2, getColumnSqlNames(cols)));
        # issue #6495: a recursive query is placed in the statement as the database needs it
        if (select_parts.rq) {
            return getRecursiveInsertSelectSqlImpl(insert_sql, select_parts.with_sql, select_parts.select_sql,
                select_parts.rq);
        }
        return insert_sql + " " + select_parts.select_sql;
    }

    private validateInsertFromSelectCardinality(list<auto> target_columns, AbstractTable source,
            *hash<auto> select_hash) {
        if (select_hash.superquery) {
            return;
        }

        if (select_hash.columns) {
            softlist<auto> source_columns = select_hash.columns;
            foreach auto column in (source_columns) {
                if (column.typeCode() == NT_STRING && column =~ /(^|\.)\*$/) {
                    return;
                }
            }
            if (source_columns.size() != target_columns.size()) {
                throw "COLUMN-ERROR", sprintf("%s: insert-select has %d target columns but %d source select "
                    "expressions", getDesc(), target_columns.size(), source_columns.size());
            }
            return;
        }

        # issue #6495: the outer select of a recursive query selects the columns of its common table expression
        if (exists select_hash.recursive) {
            if (!select_hash.join && select_hash.recursive.typeCode() == NT_HASH
                    && select_hash.recursive.columns.typeCode() == NT_LIST) {
                int cte_column_count = select_hash.recursive.columns.size()
                    + (exists select_hash.recursive.depth ? 1 : 0);
                if (cte_column_count != target_columns.size()) {
                    throw "COLUMN-ERROR", sprintf("%s: insert-select has %d target columns but the common table "
                        "expression of the recursive query has %d columns", getDesc(), target_columns.size(),
                        cte_column_count);
                }
            }
            return;
        }

        if (!select_hash.join) {
            int source_column_count = source.describeIntern().size();
            if (source_column_count != target_columns.size()) {
                throw "COLUMN-ERROR", sprintf("%s: insert-select has %d target columns but the source table has %d "
                    "columns", getDesc(), target_columns.size(), source_column_count);
            }
        }
    }

    #! this method inserts data from the given iterator argument (whose @ref Qore::AbstractIterator::getValue() "getValue()" method must return a hash giving row values) into the current table; the transaction is committed if successful, if an error occurs then it is rolled back
    /** @par Example:
        @code{.py}
int rows = table.insertFromIteratorCommit(i);
        @endcode

        @param i the @ref Qore::AbstractIterator argument that will provide the data to insert into the current table; the @ref Qore::AbstractIterator::getValue() "getValue()" method of this object must return a hash giving row values (for example, the @ref Qore::SQL::AbstractSQLStatement class is well-suited to be used here); note that the iterator is assumed to return the same columns in every element
        @param opt a hash of options for the insert operation; see @ref SqlUtil::AbstractTable::InsertFromIteratorOptions for common options; each driver can support additional driver-specific options

        @return the number of rows inserted

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted

        @see
        - insertFromIterator()
        - upsertFromIterator()
        - upsertFromIteratorCommit()
    */
    int insertFromIteratorCommit(Qore::AbstractIterator i, *hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();

        return insertFromIteratorIntern(i, opt);
    }

    #! this method inserts data from the given iterator argument (whose @ref Qore::AbstractIterator::getValue() "getValue()" method must return a hash giving row values) into the current table; no transaction management is performed with this method
    /** @par Example:
        @code{.py}
int rows = table.insertFromIterator(i);
        @endcode

        @param i the @ref Qore::AbstractIterator argument that will provide the data to insert into the current table; the @ref Qore::AbstractIterator::getValue() "getValue()" method of this object must return a hash giving row values (for example, the @ref Qore::SQL::AbstractSQLStatement class is well-suited to be used here); note that the iterator is assumed to return the same columns in the same order in every element
        @param opt a hash of options for the insert operation; see @ref SqlUtil::AbstractTable::InsertFromIteratorOptions for common options; each driver can support additional driver-specific options; note that this method ignores any \c "commit_block" option

        @return the number of rows inserted

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted

        @see
        - insertFromIterator()
        - upsertFromIterator()
        - upsertFromIteratorCommit()
    */
    int insertFromIterator(Qore::AbstractIterator i, *hash<auto> opt) {
        return insertFromIteratorIntern(i, opt - "commit_block");
    }

    #! A legacy @ref SqlUtil::AbstractTable::insertFromIterator() wrapper
    deprecated int insertFromIteratorNoCommit(Qore::AbstractIterator i, *hash<auto> opt) {
        return insertFromIteratorIntern(i, opt - "commit_block");
    }

    private int insertFromIteratorIntern(Qore::AbstractIterator i, *hash<auto> opt) {
        # check upsert options
        validateOptionsIntern("OPTION-ERROR", getInsertFromIteratorOptions(), \opt);

        if (!i.next())
            return 0;

        # get initial row
        hash<auto> row = i.getValue();

        # make insert statement template
        string sql = sprintf("insert into %s (%s) values (%s)", getSqlName(), (foldl $1 + "," + $2, (map getColumnSqlName($1), keys row)),
                                (foldl $1 + "," + $2, (map getColumnValuePlaceholder($1), keys row)));
        AbstractSQLStatement stmt = ds.getSQLStatement();
        stmt.prepare(sql);

        opt.change_count = 0;
        int rc = 0;
        do {
            execData(stmt, opt, getRowBindArgs(row));
            if (opt.info_callback)
                opt.info_callback(getSqlName(), row, UR_Inserted);
            ++rc;

            if (opt.commit_block) {
                if (++opt.change_count >= opt.commit_block) {
                    ds.commit();
                    opt.change_count = 0;
                }
            }
        } while (i.next() && (row = i.getValue()));

        return rc;
    }

    #! update or insert the data in the table according to the hash argument; the table must have a unique key to do this; the transaction is committed if successful, if an error occurs then it is rolled back
    /** @par Example:
        @code{.py}
table.upsertCommit(row);
        @endcode

        @param row a hash representing the row to insert or update
        @param upsert_strategy see @ref upsert_options for possible values for the upsert strategy
        @param opt a hash of options for the upsert operation; see @ref SqlUtil::AbstractTable::UpsertOptions for common options; each driver can support additional driver-specific options

        @return an integer code giving the result of the update; see @ref upsert_results for more information

        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
        @throw UPSERT-ERROR no primary key, unique constraint, or unique index for upsert; not all columns of the unique constraint/index are used in the upsert statement

        @note if upserting multiple rows; it's better to use getBulkUpsertClosure(), getUpsertClosure(), or getUpsertClosureWithValidation() and execute the closure on each row; when using this method, the overhead for setting up the upsert is made for each row which is very inefficient
    */
    int upsertCommit(hash<auto> row, int upsert_strategy = UpsertAuto, *hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();

        return upsert(row, upsert_strategy, opt);
    }

    #! update or insert the data in the table according to the hash argument; the table must have a unique key to do this
    /** @par Example:
        @code{.py}
table.upsert(row);
        @endcode

        @param row a hash representing the row to insert or update
        @param upsert_strategy see @ref upsert_options for possible values for the upsert strategy
        @param opt a hash of options for the upsert operation; see @ref SqlUtil::AbstractTable::UpsertOptions for common options; each driver can support additional driver-specific options

        @return an integer code giving the result of the update; see @ref upsert_results for more information

        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
        @throw UPSERT-ERROR no primary key, unique constraint, or unique index for upsert; not all columns of the unique constraint/index are used in the upsert statement

        @note if upserting multiple rows; it's better to use getBulkUpsertClosure(), getUpsertClosure(), or getUpsertClosureWithValidation() and execute the closure on each row; when using this method, the overhead for setting up the upsert is made for each row which is very inefficient
    */
    int upsert(hash<auto> row, int upsert_strategy = UpsertAuto, *hash<auto> opt) {
        return getUpsertClosure(row, upsert_strategy, opt)(row);
    }

    #! A legacy @ref SqlUtil::AbstractTable::upsert() wrapper
    deprecated int upsertNoCommit(hash<auto> row, int upsert_strategy = UpsertAuto) {
        return getUpsertClosure(row, upsert_strategy)(row);
    }

    #! returns a closure that can be executed given a hash argument representing a single row that will be updated or inserted in the database with the given upsert strategy; the table must have a unique key to do this; the closure returned does not check the input hash for validity
    /** @par Example:
        @code{.py}
Datasource ds("pgsql:user/pass@db%localhost");
Table table(ds, "table_name");
code upsert = table.getUpsertClosure(row, AbstractTable::UpsertSelectFirst);
on_success ds.commit();
on_error ds.rollback();
map upsert($1), row_list;
        @endcode

        @param row a hash representing an example row to insert or update; every row passed to the upsert closure
        returned must have the same keys in the same order
        @param upsert_strategy see @ref upsert_options for possible values for the upsert strategy
        @param opt a hash of options for the upsert operation; see @ref SqlUtil::AbstractTable::UpsertOptions for
        common options; each driver can support additional driver-specific options

        @return a closure that can be executed given a hash argument representing a single row that will be updated or
        inserted in the database with the given upsert strategy; the closure returned does not check the input hash
        for validity; the closure has the following signature:
        @code{.py} int sub upsert(hash<auto> row) {} @endcode
        The return value of the closure is an integer code giving the result of the update; see @ref upsert_results
        for more information

        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
        @throw UPSERT-ERROR no primary key, unique constraint, or unique index for upsert; not all columns of the
        unique constraint/index are used in the upsert statement

        @note the row values passed to the closure for upserting are not checked if they match the example row passed
        to the getUpsertClosure() method; passing non-conforming data will cause errors; see
        @ref SqlUtil::AbstractTable::getUpsertClosureWithValidation() for a similar method that returns a validating
        closure; the closure returned by this method is faster than the one returned by
        @ref SqlUtil::AbstractTable::getUpsertClosure() since there is no validation

        @note the SQL of the closure is made with the table's description when the closure is made; the closure keeps
        working after @ref clear(), but does not follow a change of the table's definition in the database

        @note a row of list values (bulk DML: its first value is a list, except a value of a PostgreSQL array column,
        which is a row of list values if it is a list of lists; a column that is not a list has its value in every
        row) can be given to a closure made from a row of list values (a closure made from a hash row upserts hash
        rows without any other cost, and passes a row of list values to the driver as it is, which only the Oracle
        driver binds as arrays; getBulkUpsertClosure() and upsertFromIterator() take both);
        its rows are upserted with array binding where the
        driver supports it for the strategy, otherwise row by row, and the closure returns @ref UR_Verified for it (a
        driver that binds arrays may return the code of the row for a row of one-element lists), or
        @ref UR_Unchanged for a row of empty lists; lists of different lengths raise \c UPSERT-ERROR before any row
        is upserted
    */
    code<int(hash<auto>)> getUpsertClosure(hash<auto> row, int upsert_strategy = UpsertAuto, *hash<auto> opt) {
        # check upsert options
        validateOptionsIntern("OPTION-ERROR", getUpsertOptions(), \opt);

        if (upsert_strategy == UpsertAuto) {
            upsert_strategy = emptyDataIntern() ? UpsertInsertFirst : UpsertUpdateFirst;
        }

        # accommodate for bulk DML
        hash<auto> orig_row = row;
        row = getBulkUpsertExampleRow(row);

        hash<auto> upsert_row;
        if (opt.upsert_columns) {
            hash<auto> uch = map {$1: True}, opt.upsert_columns;
            if (*hash<auto> invalid_cols = (uch - keys row)) {
                throw "UPSERT-ERROR", sprintf("%s: 'upsert_columns' contains the following columns not referenced in "
                    "the row data: %s", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorNames(keys invalid_cols));
            }
            upsert_row = map {$1: NOTHING}, opt.upsert_columns;
        } else {
            upsert_row = row;
        }

        Columns cols = checkUpsertRow(upsert_row, \upsert_strategy);

        code<int(hash<auto>)> c = getUpsertStrategyClosure(cols, row, upsert_strategy, opt);
        # the SQL converts the key values by the types of the values of the example row (ex: MySQL converts a number
        # bound as a string to an integer column otherwise than a float): a row whose key values need other
        # conversions uses a closure of its own, made from it (issue #6676)
        *hash<string, string> casts = getUpsertKeyCastTypes(cols);
        if (!casts) {
            # a closure made from a row of list values (bulk DML) upserts its rows row by row (issue #6691)
            return getUpsertRowsClosure(orig_row, c);
        }
        # the conversions are taken once, so that a row costs only the signature of its values
        hash<string, code> by_sig = {getUpsertCastSignatureIntern(casts, row): c};
        int strategy = upsert_strategy;
        code<int(hash<auto>)> by_row = int sub (hash<auto> r) {
            string sig = getUpsertCastSignatureIntern(casts, r);
            *code rc = by_sig{sig};
            if (!rc) {
                rc = by_sig{sig} = getUpsertStrategyClosure(cols, r, strategy, opt);
            }
            return rc(r);
        };
        # a closure made from a row of list values (bulk DML) upserts its rows row by row, each with the closure of its
        # values (issue #6691)
        return getUpsertRowsClosure(orig_row, by_row);
    }

    #! returns @ref True "True" if the row is a row of list values (bulk DML): its first value is a list
    /** a driver whose columns take lists as values (ex: PostgreSQL arrays) overrides it (issue #6691)
    */
    private bool isBulkUpsertRow(hash<auto> row) {
        return row.firstValue().typeCode() == NT_LIST;
    }

    #! returns the first row of a row of list values (bulk DML: its first value is a list), or the row itself
    /** an upsert closure is made from the first row of an example row of list values (issue #6691)
    */
    private hash<auto> getBulkUpsertExampleRow(hash<auto> row) {
        if (!isBulkUpsertRow(row)) {
            return row;
        }
        return map {$1.key: $1.value.typeCode() == NT_LIST ? $1.value[0] : $1.value}, row.pairIterator();
    }

    #! returns the upsert closure for rows like the example row
    /** a closure made from a hash row is the closure of the strategy, which upserts hash rows without any other cost;
        a closure made from a row of list values (bulk DML) upserts rows of list values and hash rows
        (getBulkUpsertRowsClosure()) (issue #6691)
    */
    private code<int(hash<auto>)> getUpsertRowsClosure(hash<auto> example_row, code c, bool array_bind = False) {
        return isBulkUpsertRow(example_row) ? getBulkUpsertRowsClosure(c, array_bind) : c;
    }

    #! returns a closure that upserts each row of a row of list values (bulk DML) with the given closure
    /** a row of list values (its first value is a list) gives a row for each element of its lists, whose value of a
        column that is not a list is the column's value; the rows are upserted one by one, as by
        getBulkUpsertClosure(), for the upsert closures of the drivers that cannot bind the lists of the row as arrays
        in the upsert statement (issue #6691); any other row is passed to the closure

        @param c the upsert closure
        @param array_bind @ref True "True" if the closure binds the lists of a row of list values as arrays (ex: an
        Oracle \c MERGE): the row is passed to the closure after its lists are checked

        The closure returns @ref UR_Verified for a row of list values that it upserts row by row, and
        @ref UR_Unchanged without executing any SQL for a row of empty lists.

        @throw UPSERT-ERROR a list of the row has another length than the first value; raised before any row is
        upserted
    */
    private code<int(hash<auto>)> getBulkUpsertRowsClosure(code c, bool array_bind = False) {
        # a hash row costs only the type check of its first value
        if (array_bind) {
            return int sub (hash<auto> r) {
                if (r.firstValue().typeCode() == NT_LIST && isBulkUpsertRow(r)) {
                    checkBulkUpsertRow(r);
                    if (!r.firstValue()) {
                        return UR_Unchanged;
                    }
                }
                return c(r);
            };
        }
        return int sub (hash<auto> r) {
            if (r.firstValue().typeCode() != NT_LIST || !isBulkUpsertRow(r)) {
                return c(r);
            }
            checkBulkUpsertRow(r);
            if (!r.firstValue()) {
                return UR_Unchanged;
            }
            map c($1), r.contextIterator();
            return UR_Verified;
        };
    }

    #! raises UPSERT-ERROR if a list of a row of list values (bulk DML) has another length than the first value
    /** (issue #6691)
    */
    private checkBulkUpsertRow(hash<auto> r) {
        int size = r.firstValue().size();
        foreach hash<auto> i in (r.pairIterator()) {
            if (i.value.typeCode() == NT_LIST && i.value.size() != size) {
                throw "UPSERT-ERROR", sprintf("%s: the lists of a row of list values (bulk DML) must have the same "
                    "length; column %s has %d element%s, the first value %d: %s", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorName(i.key), i.value.size(),
                    i.value.size() == 1 ? "" : "s", size,
                    DataProvider::AbstractDataProvider::getErrorValue(r));
            }
        }
    }

    #! returns the closure of an upsert strategy for the given key columns and example row
    private code<int(hash<auto>)> getUpsertStrategyClosure(Columns cols, hash<auto> row, int upsert_strategy,
            *hash<auto> opt) {
        switch (upsert_strategy) {
            case UpsertInsertFirst:
                return getUpsertInsertFirst(cols, row, opt);

            case UpsertUpdateFirst:
                return getUpsertUpdateFirst(cols, row, opt);

            case UpsertSelectFirst:
                return getUpsertSelectFirst(cols, row, opt);

            case UpsertInsertOnly:
                return getUpsertInsertOnly(cols, row, opt);

            case UpsertUpdateOnly:
                return getUpsertUpdateOnly(cols, row, opt);
        }

        throw "UPSERT-ERROR", sprintf("%s: invalid upsert code: %d", getDesc(), upsert_strategy);
    }

    #! returns a closure that can be executed given a hash argument representing either a single row or a set of rows (where each key value is a list of column values) that will be updated or inserted in the database with the given upsert strategy; the table must have a unique key to do this; the closure returned does not check the input hash for validity
    /** @par Example:
        @code{.py}
Datasource ds("pgsql:user/pass@db%localhost");
Table table(ds, "table_name");
code upsert = table.getBulkUpsertClosure(row, AbstractTable::UpsertSelectFirst);
on_success ds.commit();
on_error ds.rollback();
upsert(row_hash);
        @endcode

        @param example_row a hash representing an example row to insert or update; every hash passed to the upsert closure returned must have the same keys in the same order
        @param upsert_strategy see @ref upsert_options for possible values for the upsert strategy
        @param opt a hash of options for the upsert operation; see @ref SqlUtil::AbstractTable::UpsertOptions for common options; each driver can support additional driver-specific options

        @return a closure that can be executed given a hash argument representing either a single row or a set of rows (where each key value is a list of column values) that will be updated or inserted in the database with the given upsert strategy; the closure returned does not check the input hash for validity; the closure has the following signature: @code{.py} int sub upsert(hash<auto> row) {} @endcode The return value of the closure is always \c SqlUtil::AbstractTable::UR_Verified; see \c upsert_results for more information

        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
        @throw UPSERT-ERROR no primary key, unique constraint, or unique index for upsert; not all columns of the unique constraint/index are used in the upsert statement

        @note the row values passed to the closure for upserting are not checked if they match the example row passed to the getUpsertClosure() method; passing non-conforming data will cause errors; see @ref SqlUtil::AbstractTable::getUpsertClosureWithValidation() for a similar method that returns a validating closure; the closure returned by this method is faster than the one returned by @ref SqlUtil::AbstractTable::getUpsertClosure() since there is no validation

        @see
        - upsert()
        - upsertCommit()
        - getUpsertClosure()
        - getUpsertClosureWithValidation()
    */
    code<int(hash<auto>)> getBulkUpsertClosure(hash<auto> example_row, int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        code<int(hash<auto>)> upsert = getUpsertClosure(example_row, upsert_strategy, opt);
        if (isBulkUpsertRow(example_row)) {
            return int sub (hash<auto> h) {
                upsert(h);
                return UR_Verified;
            };
        }
        # an upsert closure made from a hash row upserts only hash rows, which take it directly: rows of list values
        # are upserted row by row (issue #6691)
        code<int(hash<auto>)> rows = getBulkUpsertRowsClosure(upsert);
        return int sub (hash<auto> h) {
            if (h.firstValue().typeCode() == NT_LIST && isBulkUpsertRow(h)) {
                rows(h);
            } else {
                upsert(h);
            }
            return UR_Verified;
        };
    }

    #! returns a closure for performing bulk update operations
    /** The closure accepts two hash arguments: set data and condition data.  Each can be either a single-row hash
        or a hash-of-lists (one list per column, every list having the same number of elements, one per row).
        The closure returns the number of rows affected.

        When the driver supports array binds (see @ref hasArrayBind()), the \c UPDATE statement is generated once
        from \a example_set and \a example_cond when this method is called, and each call of the closure executes
        it exactly once for all rows passed, binding every column's list of values as an array.  This requires
        that every value in \a example_set and \a example_cond is a plain bind value: update operators, field
        references, expressions, and where operators cannot be bound per row, and a @ref NULL or missing
        condition value generates \c "is null" instead of a bind placeholder; in any of these cases the closure
        falls back to executing one statement per row as for drivers without array bind support.  The values of each
        list must be of a type that the driver can bind as an array.

        The columns passed to the closure must be the columns of the example row, in any order: the keys of the set and
        condition data must be exactly the keys of \a example_set and \a example_cond, and every list must have the
        same number of elements; otherwise, an \c UPDATE-ERROR exception is thrown before any row is updated.  An empty
        condition can be passed only if \a example_cond is empty. Empty lists update nothing.

        Drivers without array bind support execute one statement per row, as @ref update() does for the row. Rows with
        the same SQL as the row before are executed with a prepared statement; a row with an operator, a field reference
        or an expression where another row has a value has a statement of its own. With array binds, if a row has one of
        these, all rows of the call are updated in the same way. On Oracle, the rows are also
        updated in this way if a value compared with a \c DATE or \c TIMESTAMP column is not a date, such as a string,
        and the value in \a example_cond is a date. A row with an operator that is refused updates no row. If the
        database rejects the statement of a row, the rows before it have been updated in the current transaction.

        Without array binds, @ref null in a column of the condition means "is null" if the first row has @ref null in
        that column; otherwise it matches no row. For example, with the condition
        <tt>{"parent": (NULL, 5, NULL)}</tt>, the first and the third row update the rows where \c parent is null, and
        with <tt>{"parent": (5, NULL)}</tt>, the second row updates nothing. The same applies to a closure that is made
        with array binds from an example with @ref null or an operator in the condition, or an operator, a field
        reference or an expression to set. With every other closure that has array binds, @ref null in the condition
        matches no row, also if a row has an operator.

        A list as the value of one row, which is a list in the list of a column, is refused before any row is updated,
        with every driver (see @ref where_clauses_lists); only the array, \c vector and \c halfvec columns of
        PostgreSQL take a list for each row, with the native \c pgsql driver. The
        first column of \a set_data tells if lists of rows or a single row is given. If it has a list, a value of
        another column that is not a list, such as a number, a string, @ref null or an operator, is the value of every
        row, also in \a cond_data. If it has a single value and a list, also one with a single element, is given in
        \a cond_data:
        - the list is refused in the same way when one statement per row is executed, and with the native \c pgsql
          driver
        - when the \c UPDATE statement binds arrays (Oracle, and other drivers with array binds), the single value is
          used for every row

        Drivers with a more efficient native bulk update (e.g. PostgreSQL \c UNNEST) override this method.

        @par Example:
        @code{.py}
code<int(hash<auto>, hash<auto>)> bulk_update = table.getBulkUpdateClosure({"status": "done"}, {"id": 1});
int rows = bulk_update({"status": ("done", "error")}, {"id": (1, 2)});
        @endcode

        @param example_set an example single-row hash of SET column values
        @param example_cond an example single-row hash of WHERE condition values
        @return a closure that accepts (hash<auto> set_data, hash<auto> cond_data) and returns the affected row
        count: the number of rows of the table that were updated, which can be other than the number of rows given.  A
        row that is updated by several statements or array elements is counted for each of them; for the single
        statement of the native \c pgsql driver, see its documentation. With array binds over JDBC, the count is -1 if
        the JDBC driver does not report it.

        @throw UPDATE-ERROR (thrown by the closure) the keys of the set or condition data do not match the keys of
        \a example_set or \a example_cond, the lists do not have the same number of elements, or a list is given as one
        value to set
        @throw WHERE-ERROR (thrown by the closure) a list is given as one compared value

        @see getBulkUpsertClosure()
    */
    code<int(hash<auto>, hash<auto>)> getBulkUpdateClosure(hash<auto> example_set, hash<auto> example_cond) {
        if (hasArrayBind()) {
            *code<int(hash<auto>, hash<auto>)> array_update = getArrayBindUpdateClosure(example_set, example_cond);
            if (array_update) {
                return array_update;
            }
        }
        return getPerRowBulkUpdateClosure(False, keys example_set, keys example_cond);
    }

    #! Returns a closure executing a bulk update in a single array-bind statement, or NOTHING if the example rows cannot be array-bound
    /** The statement is only usable when it binds exactly one placeholder per example value, in the order set
        values then condition values; any other statement shape (update operators, expressions, where operators,
        or an \c "is null" condition) returns NOTHING so that the caller can fall back to per-row execution.
    */
    private *code<int(hash<auto>, hash<auto>)> getArrayBindUpdateClosure(hash<auto> example_set,
            hash<auto> example_cond) {
        # every value must be a plain bind value: hashes are operators, field references, or expressions, and a
        # missing or NULL condition is rendered as "is null" without a placeholder
        foreach auto v in (example_set.iterator()) {
            if (v.typeCode() == NT_HASH || v.typeCode() == NT_LIST) {
                return;
            }
        }
        foreach auto v in (example_cond.iterator()) {
            if (v.typeCode() == NT_HASH || v.typeCode() == NT_LIST || v === NULL || !exists v) {
                return;
            }
        }

        hash<SqlCommandInfo> cmd = getBulkUpdateSqlImpl(example_set, example_cond);
        # the generated SQL must bind exactly one placeholder per example value
        if (cmd.args.size() != (example_set.size() + example_cond.size())) {
            return;
        }

        string sql = cmd.sql;
        list<string> set_keys = keys example_set;
        list<string> cond_keys = keys example_cond;
        code<int(hash<auto>, hash<auto>)> update_rows = getPerRowBulkUpdateClosure(True);
        # the columns of the condition whose statement is that of a date
        *list<string> date_keys = map $1, getBulkDateColumnsImpl(example_cond), example_cond{$1} instanceof date;

        return int sub (hash<auto> set_data, hash<auto> cond_data) {
            hash<BulkUpdateInfo> info = checkBulkUpdateData(set_data, cond_data, set_keys, cond_keys, True);
            if (info.has_operator) {
                return update_rows(set_data, cond_data);
            }

            # an empty set of rows updates nothing; the driver cannot bind an empty array
            if (info.rows === 0) {
                return 0;
            }

            # a value of another type has another statement than a date
            foreach string key in (date_keys) {
                if (!(cond_data{key} instanceof list<date>) && !AbstractTable::areBulkDates(cond_data{key})) {
                    return update_rows(set_data, cond_data);
                }
            }

            # bind by column name in the order the placeholders were generated: set values then condition values
            list<auto> args = set_data{set_keys}.values() + cond_data{cond_keys}.values();
            return ds.vexec(sql, args);
        };
    }

    #! Checks the data passed to a bulk update closure before the first statement
    /** A list given for a column has the values of the rows, so a list in it is the value of one row, which a bulk
        update does not take.  A value that is not a list is the value of every row.

        Only the values of a list without an element type are looked at: the other ones have no list and no operator.

        @param set_data the values to set as given to the closure
        @param cond_data the values of the condition as given to the closure
        @param set_keys the columns to set of the example row, or @ref nothing if the columns were checked before
        @param cond_keys the columns of the condition of the example row
        @param check_rows if the lists must have the same number of elements also if the first column to set has a
        single value; the lists are refused later then
        @param vector_set_keys the columns to set that take a list as the value of a row
        @param vector_cond_keys the columns of the condition that take a list as the value of a row

        @return the number of rows and if a row has an operator; the types of the values only if \a check_rows is
        @ref False "False"

        @throw UPDATE-ERROR the columns are not those of the example row, a list has another number of elements than
        the first one, or a value to set of a row is a list
        @throw WHERE-ERROR a compared value of a row is a list

        @since %SqlUtil 3.28.0
    */
    private hash<BulkUpdateInfo> checkBulkUpdateData(hash<auto> set_data, hash<auto> cond_data,
            *list<string> set_keys, *list<string> cond_keys, bool check_rows = False,
            *list<string> vector_set_keys, *list<string> vector_cond_keys) {
        checkBulkUpdateColumns(set_data, cond_data, set_keys, cond_keys);
        hash<BulkUpdateInfo> info();
        *int size;
        # only rows that are updated one by one need the types
        bool need_types = !check_rows;
        if (!check_rows) {
            check_rows = set_data.firstValue().typeCode() == NT_LIST;
        }
        int set_size = set_data.size();
        # the lists with a hash or a list, whose values must be looked at, by the number of the column
        *hash<string, list<auto>> mixed;
        foreach auto v in (set_data.values() + cond_data.values()) {
            if (v.typeCode() != NT_LIST) {
                info.has_single_value = True;
                if (v.typeCode() == NT_HASH && AbstractTable::isBulkUpdateOperator(v, $# < set_size)) {
                    info.has_operator = True;
                }
                continue;
            }
            if (!exists size) {
                size = v.size();
            } else if (check_rows && v.size() != size) {
                throwBulkUpdateSizeError($# < set_size ? "set" : "condition",
                    ((keys set_data) + (keys cond_data))[$#], v.size(), size);
            }
            if (!ValueListTypes{v.fullType()} && (need_types || !AbstractTable::hasOneValueType(v))) {
                *list<int> types = AbstractTable::getBulkUpdateTypes(v, $# < set_size);
                if (types) {
                    if (inlist(NT_HASH, types) || inlist(NT_LIST, types)) {
                        mixed{$#} = v;
                    }
                    if (AbstractTable::hasBulkUpdateShape(types, $# < set_size)) {
                        info.types{$#} = types;
                    }
                }
            }
        }
        info.rows = size;
        if (!mixed) {
            return info;
        }
        foreach hash<auto> i in (mixed.pairIterator()) {
            int col = i.key.toInt();
            bool set = col < set_size;
            foreach auto v in (i.value) {
                int t = v.typeCode();
                if (t == NT_HASH) {
                    if (!info.has_operator && AbstractTable::isBulkUpdateOperator(v, set)) {
                        info.has_operator = True;
                    }
                } else if (t == NT_LIST) {
                    string column = ((keys set_data) + (keys cond_data))[col];
                    checkBulkUpdateRowList(set, column, v,
                        inlist(column, (set ? vector_set_keys : vector_cond_keys) ?? ()));
                }
            }
        }
        return info;
    }

    #! Raises an exception for a list as the value of one row, except the numbers of a vector column
    private:internal checkBulkUpdateRowList(bool set, string column, list<auto> value, bool vector) {
        # the value of a vector column has numbers and no lists
        if (vector) {
            if (ValueListTypes{value.fullType()}) {
                return;
            }
            *list<auto> v = (map $1, value, $1 instanceof list<auto>)[0];
            if (!exists v) {
                return;
            }
            value = v;
        }
        hash<QueryInfo> info(<QueryInfo>{
            "list_context": <ListValueContext>{"table": self, "op": set ? ListAssignmentOp : OP_EQ, "column": column,
                "exact_name": True},
        });
        describeIntern();
        throw set ? "UPDATE-ERROR" : "WHERE-ERROR", getListValueErrorDesc(info, column, value.size());
    }

    #! Raises the exception for a list with another number of elements than the first one
    private throwBulkUpdateSizeError(string desc, string column, int rows, int size) {
        throw "UPDATE-ERROR", sprintf("%s: the %s column %s has a list with %d element%s in the data "
            "passed to the bulk update closure, but the first list has %d; every list must have one "
            "element for each row", getDesc(), desc,
            DataProvider::AbstractDataProvider::getErrorName(column), rows, rows == 1 ? "" : "s", size);
    }

    #! Returns @ref True "True" if a hash in the data of a bulk update is an operator, a reference or an expression
    /** @param v the hash; a bind hash is a value and no operator; any other hash as a compared value is handled as an
        operator, so that it is refused as with @ref update()
        @param set if it is a value to set: then, a plain hash with a key \c "op" is a value, but a column operator and
        a where operator are handled as operators, so that they are refused as with @ref update()
    */
    private:internal static bool isBulkUpdateOperator(hash<auto> v, bool set) {
        return v.hasKey("uop") || v.hasKey("cop") || (set ? v instanceof hash<OperatorInfo> : !v.hasKey("^value^"))
            || v instanceof hash<DataProviderFieldReference> || v instanceof hash<DataProviderExpression>;
    }

    #! Returns the row of data with lists of one element, or @ref nothing if it has another list
    private:internal static *hash<auto> getSingleBulkRow(hash<auto> data) {
        hash<auto> rv = {};
        foreach string key in (keys data) {
            auto v = data{key};
            if (v instanceof list<auto>) {
                if (v.size() != 1 || v[0] instanceof list<auto>) {
                    return;
                }
                v = v[0];
            }
            rv{key} = v;
        }
        return rv;
    }

    #! Checks that the columns passed to a bulk update closure are those of the example row, if they are given
    private:internal checkBulkUpdateColumns(hash<auto> set_data, hash<auto> cond_data, *list<string> set_keys,
            *list<string> cond_keys) {
        if (!exists set_keys) {
            return;
        }
        # the names are compared one by one only if their order is another one
        if (keys set_data != set_keys) {
            checkBulkUpdateKeys("set", set_data, set_keys);
        }
        if (keys cond_data != cond_keys) {
            checkBulkUpdateKeys("condition", cond_data, cond_keys);
        }
    }

    #! Verifies that the data passed to a bulk update closure has exactly the example keys
    private checkBulkUpdateKeys(string desc, hash<auto> data, list<string> expected) {
        if (data.size() == expected.size()) {
            bool ok = True;
            foreach string k in (expected) {
                if (!data.hasKey(k)) {
                    ok = False;
                    break;
                }
            }
            if (ok) {
                return;
            }
        }
        throw "UPDATE-ERROR", sprintf("%s: the %s columns passed to the bulk update closure (%s) do not match the "
            "columns of the example row passed to AbstractTable::getBulkUpdateClosure() (%y)", getDesc(), desc,
            DataProvider::AbstractDataProvider::getErrorNames(keys data), expected);
    }

    #! Returns a bulk update closure executing one statement per row
    /** Each row is updated as with @ref update().  Rows with the same SQL as the row before are executed with the
        statement prepared for it.

        @param null_matches_none if @ref True "True", @ref null as a compared value matches no row, as with a statement
        for all rows; otherwise the first row gives the meaning of @ref null for each column of the condition
        @param set_keys the columns to set of the example row, if the closure checks the columns and the number of rows
        @param cond_keys the columns of the condition of the example row
    */
    private code<int(hash<auto>, hash<auto>)> getPerRowBulkUpdateClosure(bool null_matches_none = False,
            *list<string> set_keys, *list<string> cond_keys) {
        return int sub (hash<auto> set_data, hash<auto> cond_data) {
            auto first = set_data.firstValue();
            if (first instanceof list<auto>) {
                *hash<auto> row;
                *hash<auto> row_cond;
                if (first.size() == 1) {
                    self.checkBulkUpdateColumns(set_data, cond_data, set_keys, cond_keys);
                    row = AbstractTable::getSingleBulkRow(set_data);
                    row_cond = AbstractTable::getSingleBulkRow(cond_data);
                }
                if (!exists row || !exists row_cond) {
                    # all rows are checked before the first one is updated
                    hash<BulkUpdateInfo> info = self.checkBulkUpdateData(set_data, cond_data, set_keys, cond_keys);
                    return self.updateBulkRows(set_data, cond_data, null_matches_none, info.types ?? {});
                }
                # lists with one row are a single row
                set_data = row;
                cond_data = row_cond;
            } else if (inlist(NT_LIST, (map $1.typeCode(), set_data.values() + cond_data.values()))) {
                # the lists are refused as with more rows
                self.checkBulkUpdateData(set_data, cond_data, set_keys, cond_keys);
            } else {
                # update() checks the values of a single row
                self.checkBulkUpdateColumns(set_data, cond_data, set_keys, cond_keys);
            }
            if (null_matches_none && (map True, cond_data.iterator(), $1 === NULL || !exists $1)) {
                # the operators are checked all the same
                self.getUpdateSql(set_data, cond_data);
                return 0;
            }
            return self.update(set_data, cond_data);
        };
    }

    #! Returns @ref True "True" if the values are known to be of one simple type, @ref null or @ref nothing
    /** The assignment to a typed list takes less time than the type of each value

        @param v the values

        @return @ref False "False" if the values must be looked at
    */
    private:internal static bool hasOneValueType(list<auto> v) {
        int type = NT_NOTHING;
        foreach auto value in (v) {
            type = value.typeCode();
            if (type != NT_NULL && type != NT_NOTHING) {
                break;
            }
        }
        try {
            # a value of another type is not converted
            switch (type) {
                case NT_INT: {
                    list<*int> values = v;
                    return True;
                }
                case NT_STRING: {
                    list<*string> values = v;
                    return True;
                }
                case NT_DATE: {
                    list<*date> values = v;
                    return True;
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "RUNTIME-TYPE-ERROR") {
                rethrow;
            }
        }
        return False;
    }

    #! Returns the types of the values of a column, or @ref nothing if none of them is looked at
    /** Most lists have plain values only, which is found out in less time than the type of each value

        @param v the values
        @param set if they are values to set

        @return @ref nothing if the values to set have no hash, object or list, or if the compared values are integers,
        strings and dates
    */
    private:internal static *list<int> getBulkUpdateTypes(list<auto> v, bool set) {
        if (set) {
            try {
                # a hash, an object or a list is no string
                softlist<*softstring> strings = v;
                return;
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "RUNTIME-TYPE-ERROR") {
                    rethrow;
                }
            }
        } else if (!(map True, v, !($1 instanceof int || $1 instanceof string || $1 instanceof date))) {
            return;
        }
        return map $1.typeCode(), v;
    }

    #! Returns @ref True "True" if the types of the values of a column can give rows with other SQL
    /** The SQL of a value to set is the same for each type but a hash or an object; in the condition, @ref null,
        @ref nothing can have other SQL too; see @ref getBulkDateColumnsImpl() for the values that have other SQL
        with one driver

        @param types the types of the values
        @param set if they are values to set
    */
    private:internal static bool hasBulkUpdateShape(list<int> types, bool set) {
        return inlist(NT_HASH, types) || inlist(NT_OBJECT, types)
            || (!set && (inlist(NT_NULL, types) || inlist(NT_NOTHING, types)));
    }

    #! Returns the types of the values of each column where they can give other SQL, by the number of the column
    private:internal static hash<string, list<int>> getBulkUpdateShapeTypes(hash<auto> set_data,
            hash<auto> cond_data) {
        hash<string, list<int>> rv = {};
        int set_size = set_data.size();
        foreach auto v in (set_data.values() + cond_data.values()) {
            if (v instanceof list<auto> && !ValueListTypes{v.fullType()}) {
                *list<int> col_types = AbstractTable::getBulkUpdateTypes(v, $# < set_size);
                if (col_types && AbstractTable::hasBulkUpdateShape(col_types, $# < set_size)) {
                    rv{$#} = col_types;
                }
            }
        }
        return rv;
    }

    #! Updates the rows of a bulk update with one statement per row
    /** The types of the values of a row, its shape, give its SQL.  The SQL of a shape is generated with its first row
        and kept for the other rows of the call; nothing is kept for the next call or shared with another thread.  A row
        with an operator has SQL of its own, which is not kept.

        @param set_data the values to set, with a list for the first column
        @param cond_data the values of the condition
        @param null_matches_none see @ref getPerRowBulkUpdateClosure()
        @param types the types of the values of each column where they can give other SQL, as returned by
        @ref checkBulkUpdateData(); if @ref nothing, they are read from the data

        @return the number of rows updated
    */
    private int updateBulkRows(hash<auto> set_data, hash<auto> cond_data, bool null_matches_none,
            *hash<string, list<int>> types) {
        int size = set_data.firstValue().size();
        if (!size) {
            return 0;
        }
        # the values of the columns in the order of the arguments; a value that is not a list is that of every row
        list<list<auto>> cols;
        if (!exists types) {
            types = AbstractTable::getBulkUpdateShapeTypes(set_data, cond_data);
        }
        foreach auto v in (getRowBindArgs(set_data) + getRowBindArgs(cond_data)) {
            if (v instanceof list<auto>) {
                push cols, v;
            } else {
                push cols, map v, xrange(size);
            }
        }
        # the columns where a date has other SQL than another value with this driver
        foreach string key in (getBulkDateColumnsImpl(cond_data)) {
            auto v = cond_data{key};
            if (v instanceof list<auto> && !AbstractTable::areBulkDates(v)) {
                types{set_data.size() + (map $#, keys cond_data, $1 == key)[0]} = map $1.typeCode(), v;
            }
        }
        # the shape of a row is only made from the columns whose types can give other SQL
        list<list<int>> mixed = types ? types.values() : ();
        *list<int> only_mixed = mixed.size() == 1 ? mixed[0] : NOTHING;
        *int current_type;
        # the columns of the condition where NULL is "is null"; in the other ones, it matches no row
        hash<string, bool> is_null = {};
        if (!null_matches_none) {
            is_null = map {$1.key: True}, cond_data.pairIterator(),
                ($1.value instanceof list<auto> ? $1.value[0] : $1.value) === NULL
                || !exists ($1.value instanceof list<auto> ? $1.value[0] : $1.value);
        }

        # a refused operator updates no row
        *hash<string, hash<BulkUpdateShape>> operator_rows = types
            ? getBulkUpdateOperatorRows(set_data, cond_data, size, types, is_null)
            : NOTHING;

        hash<string, hash<BulkUpdateShape>> shapes;
        *hash<BulkUpdateShape> current;
        *string current_shape;
        *AbstractSQLStatement stmt;
        *string stmt_sql;
        bool executed;
        int uc = 0;
        for (int i = 0; i < size; ++i) {
            if (!current || (only_mixed && only_mixed[i] != current_type) || mixed.size() > 1) {
                string shape = only_mixed
                    ? string(only_mixed[i])
                    : (mixed ? (foldl $1 + "," + $2, (map string($1[i]), mixed)) : "");
                if (!current || shape != current_shape) {
                    current = shapes{shape};
                    current_shape = shape;
                    if (!current) {
                        current = (operator_rows ? operator_rows{string(i)} : NOTHING)
                            ?? getBulkUpdateShape(set_data, cond_data, i, is_null);
                        if (current.keep && shapes.size() < MaxBulkUpdateShapes) {
                            shapes{shape} = current;
                        }
                    }
                }
                if (only_mixed) {
                    current_type = only_mixed[i];
                }
            }
            if (!current.no_match) {
                list<auto> args = current.args
                    ?? (current.arg_cols ? (map cols[$1][i], current.arg_cols) : (map $1[i], cols));
                if (!executed) {
                    uc += execData(NOTHING, current.sql, args);
                    executed = True;
                } else {
                    if (stmt_sql !== current.sql) {
                        # get an unexecuted statement for the datasource; getStatement() would execute a select
                        stmt = ds.getSQLStatement();
                        stmt.prepare(current.sql);
                        stmt_sql = current.sql;
                    }
                    stmt.execArgs(args);
                    uc += stmt.affectedRows();
                }
            }
            if (!current.keep) {
                # the next row has SQL of its own
                current = NOTHING;
            }
        }
        return uc;
    }

    #! Returns the SQL of the rows with an operator or another hash, by the number of the row
    /** @param set_data the values to set
        @param cond_data the values of the condition
        @param size the number of rows
        @param types the types of the values of each column where they can give other SQL
        @param is_null see @ref getBulkUpdateShape()
    */
    private:internal *hash<string, hash<BulkUpdateShape>> getBulkUpdateOperatorRows(hash<auto> set_data,
            hash<auto> cond_data, int size, hash<string, list<int>> types, hash<string, bool> is_null) {
        *list<list<int>> cols = map $1, types.iterator(), inlist(NT_HASH, $1) || inlist(NT_OBJECT, $1);
        if (!cols) {
            return;
        }
        hash<string, hash<BulkUpdateShape>> rv;
        for (int i = 0; i < size; ++i) {
            if (map True, cols, $1[i] == NT_HASH || $1[i] == NT_OBJECT) {
                rv{string(i)} = getBulkUpdateShape(set_data, cond_data, i, is_null);
            }
        }
        return rv;
    }

    #! Returns the SQL of one row of a bulk update
    /** @param set_data the values to set
        @param cond_data the values of the condition
        @param i the number of the row
        @param is_null the columns of the condition where @ref null gives "is null"; in the other ones, it matches no
        row
    */
    private:internal hash<BulkUpdateShape> getBulkUpdateShape(hash<auto> set_data, hash<auto> cond_data, int i,
            hash<string, bool> is_null) {
        hash<auto> row = map {$1.key: $1.value instanceof list<auto> ? $1.value[i] : $1.value},
            set_data.pairIterator();
        hash<auto> row_cond = map {$1.key: $1.value instanceof list<auto> ? $1.value[i] : $1.value},
            cond_data.pairIterator();
        hash<SqlCommandInfo> cmd = getBulkUpdateSqlImpl(row, row_cond);
        hash<BulkUpdateShape> rv(<BulkUpdateShape>{
            "sql": cmd.sql,
            "no_match": (map True, row_cond.pairIterator(),
                ($1.value === NULL || !exists $1.value) && !is_null{$1.key}) ? True : False,
        });
        # NULL in the condition has no argument, as it gives "is null"
        list<auto> args = getRowBindArgs(row)
            + getRowBindArgs(map {$1.key: $1.value}, row_cond.pairIterator(), $1.value !== NULL && exists $1.value);
        # an operator has its own SQL and arguments; the comparison of the arguments is a safeguard: no other value is
        # known to have arguments of its own, and the SQL would not be kept for one
        if ((map True, row.values() + row_cond.values(), $1.typeCode() == NT_HASH || $1.typeCode() == NT_OBJECT)
            || cmd.args !== args) {
            rv.args = cmd.args;
            return rv;
        }
        rv.keep = True;
        if (args.size() != row.size() + row_cond.size()) {
            rv.arg_cols = map $#, row.values() + row_cond.values(),
                $# < row.size() || ($1 !== NULL && exists $1);
        }
        return rv;
    }

    #! Returns @ref True "True" if a compared value or each value of a list is a date, @ref null or @ref nothing
    private:internal static bool areBulkDates(auto v) {
        if (!(v instanceof list<auto>)) {
            return v instanceof date || v === NULL || !exists v;
        }
        try {
            # a value of another type is not converted to a date
            list<*date> dates = v;
            return True;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "RUNTIME-TYPE-ERROR") {
                rethrow;
            }
        }
        return False;
    }

    #! Returns the columns of a condition where a date has other SQL than a value of another type
    /** A driver whose @ref getWhereColumnComparisonIntern() writes other SQL for a date overrides this method and
        @ref getBulkUpdateSqlImpl()

        @param cond the condition

        @return the keys of \a cond of these columns

        @since %SqlUtil 3.28.0
    */
    private *list<string> getBulkDateColumnsImpl(hash<auto> cond) {
    }

    #! Returns the SQL of an update that is executed with the values of more than one row
    /** The SQL must be right for each value of the same type, except for @ref null and operators in the condition; the
        default is the SQL of @ref getUpdateSql()

        @param set the values to set of the row that the SQL is made from
        @param cond the condition of the row

        @since %SqlUtil 3.28.0
    */
    private hash<SqlCommandInfo> getBulkUpdateSqlImpl(hash<auto> set, hash<auto> cond) {
        return getUpdateSql(set, cond);
    }

    #! returns a closure that can be executed given a hash argument representing a single row that will be updated or inserted in the database with the given upsert strategy; the table must have a unique key to do this; the closure returned checks the input hash for validity
    /** @par Example:
        @code{.py}
Datasource ds("pgsql:user/pass@db%localhost");
Table table(ds, "table_name");
code upsert = table.getUpsertClosureWithValidation(row, AbstractTable::UpsertSelectFirst);
on_success ds.commit();
on_error ds.rollback();
map upsert($1), row_list;
        @endcode

        @param example_row a hash representing an example row to insert or update; every row passed to the upsert closure returned must have the same keys in the same order or the closure returned will throw an \c UPSERT-ERROR exception
        @param upsert_strategy see @ref upsert_options for possible values for the upsert strategy
        @param opt a hash of options for the upsert operation; see @ref SqlUtil::AbstractTable::UpsertOptions for common options; each driver can support additional driver-specific options

        @return a closure that can be executed given a hash argument representing a single row that will be updated or inserted in the database with the given upsert strategy; the closure has the following signature: @code{.py} int sub upsert(hash<auto> row) {} @endcode The return value of the closure is an integer code giving the result of the update; see @ref upsert_results for more information

        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
        @throw UPSERT-ERROR no primary key, unique constraint, or unique index for upsert; not all columns of the unique constraint/index are used in the upsert statement

        @note the row values passed to the closure for upserting are checked if they match the example row passed to the getUpsertClosure() method; passing non-conforming data to the closure will cause the closure to throw an \c UPSERT-ERROR exception; see @ref SqlUtil::AbstractTable::getUpsertClosure() for a similar method that returns a non-validating closure; the closure returned by this method is a little slower than the one returned by @ref SqlUtil::AbstractTable::getUpsertClosure() since each row is validated
    */
    code<int(hash<auto>)> getUpsertClosureWithValidation(hash<auto> example_row, int upsert_strategy = UpsertAuto, *hash<auto> opt) {
        code<int(hash<auto>)> upsert = getUpsertClosure(example_row, upsert_strategy, opt);

        return int sub (hash<auto> row) {
            if (!row.compareKeys(example_row)) {
                throw "UPSERT-ERROR", sprintf("%s: the keys in the row passed to the upsert closure (%s) do not "
                    "match the keys passed to AbstractTable::getUpsertClosureWithValidation() (%y)", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorValue(row.keys), keys example_row);
            }
            return upsert(row);
        };
    }

    #! this method upserts or merges data from the given iterator argument (whose @ref Qore::AbstractIterator::getValue() "getValue()" method must return a hash giving row values) into the current table; the transaction is committed if successful, if an error occurs then it is rolled back
    /** @par Example:
        @code{.py}
hash h = table.upsertFromIterator(i, AbstractTable::UpsertUpdateFirst);
        @endcode

        @param i the @ref Qore::AbstractIterator argument that will provide the data to upsert or merge into the current table; the @ref Qore::AbstractIterator::getValue() "getValue()" method of this object must return a hash giving row values (for example, the @ref Qore::SQL::SQLStatement class is well-suited to be used here); a row can be a row of list values (bulk DML: its first value is a list; see @ref getUpsertClosure()), whose rows are upserted and which is counted once, as \c "verified"; the rows have the keys of the first row in the same order (a row of list values after hash rows is recognized by the value of the first key of the first row)
        @param upsert_strategy see @ref upsert_options for possible values for the upsert strategy
        @param opt a hash of options for the upsert operation; see @ref SqlUtil::AbstractTable::UpsertOptions for common options; each driver can support additional driver-specific options

        @return @ref nothing if no actions were taken or a hash with the following keys assigned to numeric values indicating the number of rows processed (keys correspond to \c SqlUtil::AbstractTable::UpsertResultDescriptionMap keys):
        - \c "inserted": the number of rows inserted
        - \c "verified": the number of rows updated unconditionally; note that this key is returned with all upsert strategy codes other than @ref SqlUtil::AbstractTable::UpsertSelectFirst instead of \c "updated"
        - \c "updated": the number of rows updated; note that this key is only returned if \a upsert_strategy is @ref SqlUtil::AbstractTable::UpsertSelectFirst, otherwise updated rows are reported as \c "verified" since rows are updated unconditionally with other the upsert strategy codes
        - \c "unchanged": the number of rows unchanged; this key is returned with @ref SqlUtil::AbstractTable::UpsertSelectFirst,
          @ref SqlUtil::AbstractTable::UpsertInsertOnly, or @ref SqlUtil::AbstractTable::UpsertUpdateOnly, and with any
          strategy for rows with no column to update whose key exists
        - \c "deleted": the number of rows deleted; this can only be returned if \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others is @ref True "True"

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
        @throw UPSERT-ERROR no primary key, unique constraint, or unique index for upsert; not all columns of the unique constraint/index are used in the upsert statement

        @note if \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others is @ref True "True", then every row of the table whose primary key values are not those of an input row is deleted after the input data is iterated, and an empty input deletes every row (see \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others for how the values are compared).  This operation is only executed if \c delete_others is @ref True "True" and is expensive for large data sets.

        @see
        - upsertFromIteratorCommit()
        - upsertFromSelect()
        - upsertFromSelectCommit()
        - upsert()
        - upsertCommit()
        - getUpsertClosure()
        - insertFromIteratorCommit()
        - insertFromIterator()
    */
    *hash<string, int> upsertFromIteratorCommit(Qore::AbstractIterator i,
            int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();

        return upsertFromIteratorIntern(i, upsert_strategy, opt);
    }

    #! this method upserts or merges data from the given iterator argument (whose @ref Qore::AbstractIterator::getValue() "getValue()" method must return a hash giving row values) into the current table; no transaction management is performed with this method
    /** @par Example:
        @code{.py}
hash h = table.upsertFromIterator(i, AbstractTable::UpsertUpdateFirst);
        @endcode

        @param i the @ref Qore::AbstractIterator argument that will provide the data to upsert or merge into the current table; the @ref Qore::AbstractIterator::getValue() "getValue()" method of this object must return a hash giving row values (for example, the @ref Qore::SQL::SQLStatement class is well-suited to be used here); a row can be a row of list values (bulk DML: its first value is a list; see @ref getUpsertClosure()), whose rows are upserted and which is counted once, as \c "verified"; the rows have the keys of the first row in the same order (a row of list values after hash rows is recognized by the value of the first key of the first row)
        @param upsert_strategy see @ref upsert_options for possible values for the upsert strategy
        @param opt a hash of options for the upsert operation; see @ref SqlUtil::AbstractTable::UpsertOptions for common options; each driver can support additional driver-specific options; note that this method ignores any \c "commit_block" option

        @return @ref nothing if no actions were taken or a hash with the following keys assigned to numeric values indicating the number of rows processed (keys correspond to \c SqlUtil::AbstractTable::UpsertResultDescriptionMap keys):
        - \c "inserted": the number of rows inserted
        - \c "verified": the number of rows updated unconditionally; note that this key is returned with all upsert strategy codes other than @ref SqlUtil::AbstractTable::UpsertSelectFirst instead of \c "updated"
        - \c "updated": the number of rows updated; note that this key is only returned if \a upsert_strategy is @ref SqlUtil::AbstractTable::UpsertSelectFirst, otherwise updated rows are reported as \c "verified" since rows are updated unconditionally with other the upsert strategy codes
        - \c "unchanged": the number of rows unchanged; this key is returned with @ref SqlUtil::AbstractTable::UpsertSelectFirst,
          @ref SqlUtil::AbstractTable::UpsertInsertOnly, or @ref SqlUtil::AbstractTable::UpsertUpdateOnly, and with any
          strategy for rows with no column to update whose key exists
        - \c "deleted": the number of rows deleted; this can only be returned if \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others is @ref True "True"

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
        @throw UPSERT-ERROR no primary key, unique constraint, or unique index for upsert; not all columns of the unique constraint/index are used in the upsert statement

        @note if \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others is @ref True "True", then every row of the table whose primary key values are not those of an input row is deleted after the input data is iterated, and an empty input deletes every row (see \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others for how the values are compared).  This operation is only executed if \c delete_others is @ref True "True" and is expensive for large data sets.

        @see
        - upsertFromIteratorCommit()
        - upsertFromSelect()
        - upsertFromSelectCommit()
        - upsert()
        - upsertCommit()
        - getUpsertClosure()
        - insertFromIteratorCommit()
        - insertFromIterator()
    */
    *hash<string, int> upsertFromIterator(Qore::AbstractIterator i, int upsert_strategy = AbstractTable::UpsertAuto,
            *hash<auto> opt) {
        return upsertFromIteratorIntern(i, upsert_strategy, opt - "commit_block");
    }

    #! A legacy SqlUtil::AbstractTable::upsertFromIterator() wrapper
    deprecated *hash<string, int> upsertFromIteratorNoCommit(Qore::AbstractIterator i,
            int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        return upsertFromIteratorIntern(i, upsert_strategy, opt - "commit_block");
    }

    private *hash<string, int> upsertFromIteratorIntern(Qore::AbstractIterator i,
            int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        # check upsert options
        validateOptionsIntern("OPTION-ERROR", getUpsertOptions(), \opt);

        # the primary key is read from the database if it is not yet known
        list<string> pkl = opt.delete_others ? getPrimaryKeyIntern().keys() : ();
        if (opt.delete_others && !pkl) {
            # there is no key to match the rows by; the delete step raised RUNTIME-TYPE-ERROR after the input was
            # upserted
            throw "UPSERT-ERROR", sprintf("%s: the 'delete_others' option needs a primary key, which the table does "
                "not have", getDesc());
        }

        # try to get initial row
        if (!i.next()) {
            # an empty input keeps no row of the table (issue #6607)
            if (!opt.delete_others) {
                return;
            }
            opt.change_count = 0;
            hash<string, hash<auto>> none = {};
            return doDeleteOthersIntern(none, pkl, opt);
        }

        # result hash
        hash<string, int> rh;

        # the primary key values of the input for "delete_others", by their exact key
        hash<string, hash<auto>> pkh;

        hash<auto> row = i.getValue();
        # the options that each row uses are read once
        bool delete_others = opt.delete_others ?? False;
        *code info_callback = opt.info_callback;
        int commit_block = opt.commit_block ?? 0;
        # the primary key values of the rows of the current input row if it is a row of list values (bulk DML), for
        # "delete_others", checked before the row is upserted (issue #6687); the first row is checked before the upsert
        # closure is made from it
        *list<hash<auto>> bulk_keys;
        if (delete_others) {
            bulk_keys = checkDeleteOthersInputRow(row, pkl);
        }
        code upsert = getUpsertClosure(row, upsert_strategy, opt);
        # a closure made from a hash row upserts only hash rows: a row of list values (bulk DML) after it, whose first
        # column (the rows have the keys of the first row in the same order) has a list, uses a closure made from it
        # (issue #6691)
        *string bulk_check_key = isBulkUpsertRow(row) ? NOTHING : row.firstKey();
        *code bulk_upsert;

        # the number of rows by result code
        list<int> counts = (0, 0, 0, 0, 0, 0, 0);
        int change_count = 0;
        while (True) {
            int code;
            if (bulk_check_key && row{bulk_check_key} instanceof list<auto> && isBulkUpsertRow(row)) {
                if (!bulk_upsert) {
                    bulk_upsert = getUpsertClosure(row, upsert_strategy, opt);
                }
                code = bulk_upsert(row);
            } else {
                code = upsert(row);
            }
            ++counts[code];
            if (info_callback) {
                info_callback(getSqlName(), row, code);
            }

            if (commit_block && code != UR_Unchanged) {
                if (++change_count >= commit_block) {
                    ds.commit();
                    change_count = 0;
                }
            }

            # save primary key value in primary key hash if "delete_others" is set
            if (delete_others) {
                if (bulk_keys) {
                    foreach hash<auto> k in (bulk_keys) {
                        pkh{getDeleteOthersKey(k, pkl)} = k;
                    }
                } else {
                    pkh{getDeleteOthersKey(row, pkl)} = row{pkl};
                }
            }

            if (!i.next() || !(row = i.getValue())) {
                break;
            }
            if (delete_others) {
                bulk_keys = checkDeleteOthersInputRow(row, pkl);
            }
        }

        map rh{UpsertResultMap{$1}} = counts[$1.toInt()], keys UpsertResultMap, counts[$1.toInt()];

        if (delete_others) {
            opt.change_count = change_count;
            rh += doDeleteOthersIntern(pkh, pkl, opt);
        }

        return rh;
    }

    #! checks the primary key values of an input row for the "delete_others" upsert option
    /** @return NOTHING for a hash row, whose key values are checked with checkDeleteOthersRow(); for a row of list
        values (bulk DML: its first value is a list), the key values of each of its rows, which are the elements of
        the lists of the key columns, or a column's value if it is not a list; each is checked with
        checkDeleteOthersRow() (issue #6687)

        @throw UPSERT-ERROR a key value is missing or not a plain value, or the list of a key column has another
        length than the first value of a row of list values
    */
    private *list<hash<auto>> checkDeleteOthersInputRow(hash<auto> row, list<string> pkl) {
        if (row.firstValue().typeCode() != NT_LIST || !isBulkUpsertRow(row)) {
            checkDeleteOthersRow(row, pkl);
            return;
        }
        int size = row.firstValue().size();
        foreach string col in (pkl) {
            if (row{col}.typeCode() == NT_LIST && row{col}.size() != size) {
                throw "UPSERT-ERROR", sprintf("%s: the 'delete_others' option needs a value of each column of the "
                    "primary key (%y) for each row of a row of list values; the list of column %y has %d element%s, "
                    "the first value %d, in: %s", getDesc(), pkl, col, row{col}.size(),
                    row{col}.size() == 1 ? "" : "s", size, DataProvider::AbstractDataProvider::getErrorValue(row));
            }
        }
        list<hash<auto>> rv = ();
        for (int n = 0; n < size; ++n) {
            hash<auto> k = map {$1: row{$1}.typeCode() == NT_LIST ? row{$1}[n] : row{$1}}, pkl;
            checkDeleteOthersRow(k, pkl, row);
            rv += k;
        }
        return rv;
    }

    #! raises UPSERT-ERROR if an input row of an upsert with the "delete_others" option has no plain value of a
    #! column of the primary key
    /** @param row the key values to check
        @param pkl the columns of the primary key
        @param input_row the input row that gives \a row if it is a row of list values, for the error message
    */
    private checkDeleteOthersRow(hash<auto> row, list<string> pkl, *hash<auto> input_row) {
        # the row that an input row gives cannot be known without its primary key values: a missing or NULL
        # value (which the database may generate) or an operator
        foreach string col in (pkl) {
            switch (row{col}.typeCode()) {
                case NT_NOTHING:
                case NT_NULL:
                    throw "UPSERT-ERROR", sprintf("%s: the 'delete_others' option needs a value of each column "
                        "of the primary key (%y) in each input row; column %y has no value in: %s", getDesc(),
                        pkl, col, DataProvider::AbstractDataProvider::getErrorValue(input_row ?? row));
                case NT_HASH:
                case NT_LIST:
                case NT_OBJECT:
                    throw "UPSERT-ERROR", sprintf("%s: the 'delete_others' option needs a plain value of each "
                        "column of the primary key (%y) in each input row; the value of column %y is an "
                        "operator, a list or an object in: %s", getDesc(), pkl, col,
                        DataProvider::AbstractDataProvider::getErrorValue(input_row ?? row));
            }
        }
    }

    #! returns the exact key of the primary key values of a row for the "delete_others" upsert option
    /** each value is given with its type and its length, so that different values cannot give the same key (values
        joined with a separator did: ("a-b", "c") and ("a", "b-c"); issue #6580); a date is given with its
        microseconds and its UTC offset, a float as the shortest text that gives it back, and a number by its value
        (issue #6607)

        Values with the same key are stored in the same way by the database; values that the database stores in the
        same way can still have different keys (ex: a date in another time zone, a float for an integer column), which
        doDeleteOthersIntern() resolves in the database
    */
    private static string getDeleteOthersKey(hash<auto> row, list<string> pkl) {
        string key = "";
        foreach string col in (pkl) {
            auto v = row{col};
            string val;
            switch (v.typeCode()) {
                case NT_NOTHING:
                case NT_NULL:
                    key += "n;";
                    continue;
                case NT_DATE:
                    val = v.relative() ? "r" + v.toString() : "d" + v.format("YYYYMMDDHHmmSSxx Z");
                    break;
                case NT_INT:
                    val = "i" + v;
                    break;
                case NT_FLOAT:
                    val = "f" + v.toString();
                    break;
                case NT_NUMBER:
                    val = "m" + v.toString();
                    break;
                case NT_BINARY:
                    val = "b" + v.toHex();
                    break;
                case NT_STRING:
                    val = "s" + v;
                    break;
                default:
                    val = "o" + v.typeCode() + ":" + v.toString();
                    break;
            }
            key += sprintf("%d:%s;", val.length(), val);
        }
        return key;
    }

    private:internal {
        #! the operator that a list given for a column in the set clause of an update is described with
        const ListAssignmentOp = "=";

        #! Maps each binary comparison operator to its SQL spelling
        /** @since %SqlUtil 3.46
        */
        const ComparisonSql = {
            OP_LT: "<", OP_LE: "<=", OP_GT: ">", OP_GE: ">=", OP_EQ: "=", OP_NE: "!=",
        };

        #! the operators whose argument is a list of single values
        const SeveralValueOps = {
            OP_BETWEEN: True,
            OP_SUBSTR: True,
        };

        #! the operators that compare a column with a value, for which op_in() can be the operator to use with a list
        const ListComparisonOps = {
            OP_LIKE: True,
            OP_LT: True,
            OP_LE: True,
            OP_GT: True,
            OP_GE: True,
            OP_NE: True,
            OP_EQ: True,
            OP_BETWEEN: True,
        };
    }

    private {
        #! the largest number of input keys that doDeleteOthersIntern() looks up with one query
        const DeleteOthersLookupBlockSize = 100;
        #! the largest number of values that a lookup of doDeleteOthersIntern() binds (SQL Server binds at most 2100)
        const DeleteOthersLookupMaxArgs = 2000;

        #! the types that upserts convert the bound values of key columns to, by the key columns (issue #6676)
        hash<string, *hash<string, string>> upsert_key_casts;
    }

    #! returns the SQL types that the "delete_others" upsert option converts the values of key columns to when it looks them up
    /** @param pkl the columns of the primary key

        @return the SQL type of each key column whose values the database rounds or converts when it stores them (a
        numeric, date or time type, or a fixed-length character type that the database pads), as the database declares
        it (ex: \c "numeric(10,2)",
        \c "timestamp(0) without time zone"), or @ref nothing if the values are compared as they are bound

        doDeleteOthersIntern() and the upserts (issue #6676) compare a bound input value converted to this type with
        the stored value, so that a
        value that the column rounds (ex: \c 10:00:00.7 in a \c timestamp(0) column, \c 1.005 in a
        \c numeric(10,2) column, \c 1.4 in an integer column) is found; the base class returns @ref nothing; a driver
        whose database rounds values when it stores them returns the types from its catalog (issue #6635)
    */
    private *hash<string, string> getDeleteOthersKeyCastTypes(list<string> pkl) {
    }

    #! returns the SQL expression that converts a key value to the type of its column for a comparison with the stored value (issues #6635, #6676)
    /** @param expr the expression of the value (ex: \c "%v" for a bound value)
        @param type the type from getDeleteOthersKeyCastType()

        @return \c "cast(<expr> as <type>)"; a driver whose cast of a longer value truncates it returns an expression
        that gives \c NULL for such a value, so that it matches no row
    */
    private string getKeyCastExpr(string expr, string type) {
        return sprintf("cast(%s as %s)", expr, type);
    }

    #! returns the SQL type that the "delete_others" upsert option converts a bound key value to for its lookup
    /** @param type the type of the column given by getDeleteOthersKeyCastTypes()
        @param val the value of the key that is bound

        @return the type to convert the value to, or @ref nothing to compare the value as it is bound; the base class
        returns \a type; a driver whose database converts values of different types differently when it stores them
        (ex: MySQL rounds a string but a cast to an integer type truncates it) returns the type that converts the value
        as the database stores it (issues #6635, #6675)
    */
    private *string getDeleteOthersKeyCastType(string type, auto val) {
        return type;
    }

    #! returns the rows of the table with the given key values, each converted to the type of its column
    /** @param pkl the columns of the primary key
        @param casts the types to convert the values of key columns to (getDeleteOthersKeyCastTypes())
        @param key_list the key values to look up; a row is returned if its key matches any of them

        @return the key values of the rows found
    */
    private *list<hash<auto>> selectDeleteOthersKeys(list<string> pkl, hash<string, string> casts,
            list<hash<auto>> key_list) {
        list<string> conds = ();
        list<auto> args = ();
        foreach hash<auto> key in (key_list) {
            list<string> cond = ();
            hash<auto> bound();
            foreach string col in (pkl) {
                auto v = key{col};
                string cn = getColumnSqlName(col);
                if (!exists v || v === NULL) {
                    cond += cn + " is null";
                    continue;
                }
                *string ct = casts{col} ? getDeleteOthersKeyCastType(casts{col}, v) : NOTHING;
                cond += cn + " = " + (ct
                    ? getKeyCastExpr("%v", ct)
                    : (v.typeCode() == NT_STRING ? getKeyValuePlaceholder(col) : "%v"));
                bound{col} = v;
            }
            args += getRowBindArgs(bound);
            conds += "(" + cond.join(" and ") + ")";
        }
        string sql = sprintf("select %s from %s where %s",
            (map getColumnSqlName($1) + " as " + getAliasSqlName($1), pkl).join(", "), getSqlName(),
            conds.join(" or "));
        return ds.vselectRows(sql, args);
    }

    #! returns the key of each of the given columns in a row read from the table (issue #6674)
    /** @param row a row read from the table
        @param cols the columns as the table's description gives them
        @param what the operation that needs the columns, for the error message

        @return each column mapped to the key that gives its value in \a row: the column's name, or the key that is
        the name in another case (a driver may give the names of the result in lower case, ex: MySQL)

        @throw UPSERT-ERROR a column is not in the row, so that the row could not be matched by it
    */
    private hash<string, string> getResultColumnKeys(hash<auto> row, list<string> cols, string what) {
        hash<string, string> rv;
        foreach string col in (cols) {
            if (row.hasKey(col)) {
                rv{col} = col;
                continue;
            }
            string lc = col.lwr();
            *list<string> ks = select keys row, $1.lwr() == lc;
            if (ks.size() != 1) {
                throw "UPSERT-ERROR", sprintf("%s: %s cannot find the column %y in the rows read from the table "
                    "(columns: %y)", getDesc(), what, col, keys row);
            }
            rv{col} = ks[0];
        }
        return rv;
    }

    #! deletes the rows of the table that are not in the input of an upsert with the "delete_others" option
    /** @param pkh the primary key values of the input, by their exact key (getDeleteOthersKey())
        @param pkl the columns of the primary key
        @param opt the upsert options

        A row is kept if its exact key is the key of an input row.  The database may store the value of an input row
        in another form than the input gives it (ex: a date in another time zone, a float with an integer value for an
        integer column, a string with trailing spaces), so that the exact keys differ: if any row is not matched, the
        rows that the database finds for the keys of the input that matched no row are kept too (looked up in blocks
        of where hashes with their values bound, which are combined with "or").  A value of a column that rounds it
        is compared after the database converts it to the column's type (getDeleteOthersKeyCastTypes()), so that it
        is found as it was stored (issue #6635).  The rows are deleted after all are read (issue #6607).
    */
    private *hash<string, int> doDeleteOthersIntern(hash<string, hash<auto>> pkh, list<string> pkl,
            *hash<auto> opt) {
        # the rows whose exact key is not the key of an input row; only their key values are kept, unless the info
        # callback is given the rows
        list<hash<auto>> unmatched = ();
        # the names of the key columns in the rows read, which a driver may give in another case than the table's
        # description (ex: MySQL); a row's key values are always taken by these names (issue #6674)
        *hash<string, string> rkeys;
        foreach hash<auto> row in (getStatement()) {
            if (!rkeys) {
                rkeys = getResultColumnKeys(row, pkl, "the 'delete_others' option");
            }
            hash<auto> rk = (map {$1: row{rkeys{$1}}}, pkl);
            string key = getDeleteOthersKey(rk, pkl);
            if (exists pkh{key}) {
                # each key is the key of one row: the input keys that remain matched no row
                remove pkh{key};
                continue;
            }
            unmatched += {"key": rk, "row": exists opt.info_callback ? row : NOTHING};
        }
        if (!unmatched) {
            return;
        }

        # the rows that the database finds for the input keys that matched no row, looked up in blocks with their
        # values bound, so that the database compares them as the upsert did
        hash<string, bool> kept;
        # a list of where hashes is combined with "or"; a block binds at most DeleteOthersLookupMaxArgs values
        list<hash<auto>> lookup = pkh.values();
        int block_size = max(1, min(DeleteOthersLookupBlockSize, DeleteOthersLookupMaxArgs / pkl.size()));
        # the types that the database converts the bound values to, as it converts them when it stores them, so that
        # a value that the column rounds is found (issue #6635)
        *hash<string, string> casts = lookup ? getDeleteOthersKeyCastTypes(pkl) : NOTHING;
        for (int start = 0; start < lookup.size(); start += block_size) {
            list<hash<auto>> block = lookup[start..(start + block_size - 1)];
            *list<hash<auto>> found = casts
                ? selectDeleteOthersKeys(pkl, casts, block)
                : selectRows({"columns": pkl, "where": block});
            *hash<string, string> fkeys;
            foreach hash<auto> frow in (found) {
                if (!fkeys) {
                    fkeys = getResultColumnKeys(frow, pkl, "the 'delete_others' option");
                }
                kept{getDeleteOthersKey((map {$1: frow{fkeys{$1}}}, pkl), pkl)} = True;
            }
        }

        hash<string, int> rh;
        foreach hash<auto> u in (unmatched) {
            if (kept{getDeleteOthersKey(u.key, pkl)}) {
                continue;
            }
            self.del(u.key);

            ++rh.deleted;
            if (opt.info_callback) {
                opt.info_callback(getSqlName(), u.row, UR_Deleted);
            }
            if (opt.commit_block) {
                if (++opt.change_count >= opt.commit_block) {
                    ds.commit();
                    opt.change_count = 0;
                }
            }
        }

        return rh;
    }

    #! Upserts or merges data from the given foreign table and @ref select_option_hash "select option hash" into the current table
    /** @par Example:
        @code{.py}
hash<auto> h = table.upsertFromSelectCommit(table2, ("where": ("account_type": "CUSTOMER")),
    AbstractTable::UpsertUpdateFirst);
        @endcode

        The transaction is committed if successful, if an error occurs then it is rolled back.

        The table argument does not need to be in the same database as the current table; it can also
        be in a different database server or a database server of a different type (you can use this method to upsert
        or merge data to or from any database supported by SqlUtil).

        @param t the table for the source data; this does not need to be in the same database as the target (the
        current table), nor does it need to be the same database type
        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for
        information about this argument
        @param upsert_strategy see @ref upsert_options for possible values for the upsert strategy
        @param opt a hash of options for the upsert operation; see @ref SqlUtil::AbstractTable::UpsertOptions for
        common options; each driver can support additional driver-specific options

        @return @ref nothing if no actions were taken or a hash with the following keys assigned to numeric values
        indicating the number of rows processed (keys correspond to
        @ref SqlUtil::AbstractTable::UpsertResultDescriptionMap keys):
        - \c "inserted": the number of rows inserted
        - \c "verified": the number of rows updated unconditionally; note that this key is returned with all upsert
          strategy codes other than @ref SqlUtil::AbstractTable::UpsertSelectFirst instead of \c "updated"
        - \c "updated": the number of rows updated; note that this key is only returned if \a upsert_strategy is
          @ref SqlUtil::AbstractTable::UpsertSelectFirst, otherwise updated rows are reported as \c "verified" since
          rows are updated unconditionally with other the upsert strategy codes
        - \c "unchanged": the number of rows unchanged; this key is returned with @ref SqlUtil::AbstractTable::UpsertSelectFirst,
          @ref SqlUtil::AbstractTable::UpsertInsertOnly, or @ref SqlUtil::AbstractTable::UpsertUpdateOnly, and with any
          strategy for rows with no column to update whose key exists
        - \c "deleted": the number of rows deleted; this can only be returned if
          \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others is @ref True "True"

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
        @throw UPSERT-ERROR no primary key, unique constraint, or unique index for upsert; not all columns of the
        unique constraint/index are used in the upsert statement

        @note
        - if \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others is @ref True "True", then
          every row of the table whose primary key values are not those of an input row is deleted after the input
          data is iterated, and an empty input deletes every row (see \c SqlUtil::AbstractTable::UpsertOptions
          "upsert option" \c delete_others for how the values are compared).  This operation is only executed if
          \c delete_others is @ref True "True" and is expensive for large data sets.
        - this method also calls commit() or rollback() on the source table to release the transaction lock on the
          underlying source table datasource as an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object
          is used to pipeline the data to the upsert code; use upsertFromSelect() to do manual transaction management
          instead
        - unlike insertFromSelect() and insertFromSelectCommit(), this method processes arbitrary input data and
          accepts @ref SqlUtil::AbstractTable::UpsertOptions "upsert options"

        @see
        - upsertFromSelect()
        - upsertFromIterator()
        - upsertFromIteratorCommit()
        - upsert()
        - upsertCommit()
        - getUpsertClosure()
    */
    *hash<string, int> upsertFromSelectCommit(AbstractTable t, *hash<auto> sh,
            int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        on_success { ds.commit(); t.commit(); }
        on_error { ds.rollback(); t.rollback(); }

        return upsertFromSelect(t, sh, upsert_strategy, opt);
    }

    #! @ref SqlUtil::AbstractTable::upsertFromSelectCommit() variant
    *hash<string, int> upsertFromSelectCommit(Table t, *hash<auto> sh,
            int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        on_success { ds.commit(); t.commit(); }
        on_error { ds.rollback(); t.rollback(); }

        # a commit ends the result of every statement of its connection
        if (opt.commit_block && t.getTable().ds == ds) {
            return upsertFromIteratorIntern(t.selectRows(sh).iterator(), upsert_strategy, opt);
        }
        return upsertFromIteratorIntern(t.getStatement(sh), upsert_strategy, opt);
    }

    #! this method upserts or merges data from the given foreign table and @ref select_option_hash "select option hash" into the current table; no transaction management is performed with this method
    /** @par Example:
        @code{.py}
on_success { table.commit(); table2.commit(); }
on_error { table.rollback(); table2.rollback(); }
hash h = table.upsertFromSelect(table2, ("where": ("account_type": "CUSTOMER")), AbstractTable::UpsertUpdateFirst);
        @endcode

        The table argument does not need to be in the same database as the current table; it can also
        be in a different database server or a database server of a different type (you can use this method to upsert or
        merge data to or from any database supported by SqlUtil).

        @param t the table for the source data; this does not need to be in the same database as the target (the current table), nor does it need to be the same database type
        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param upsert_strategy see @ref upsert_options for possible values for the upsert strategy
        @param opt a hash of options for the upsert operation; see @ref SqlUtil::AbstractTable::UpsertOptions for common options; each driver can support additional driver-specific options; note that this method ignores any \c "commit_block" option

        @return @ref nothing if no actions were taken or a hash with the following keys assigned to numeric values indicating the number of rows processed (keys correspond to \c SqlUtil::AbstractTable::UpsertResultDescriptionMap keys):
        - \c "inserted": the number of rows inserted
        - \c "verified": the number of rows updated unconditionally; note that this key is returned with all upsert strategy codes other than @ref SqlUtil::AbstractTable::UpsertSelectFirst instead of \c "updated"
        - \c "updated": the number of rows updated; note that this key is only returned if \a upsert_strategy is @ref SqlUtil::AbstractTable::UpsertSelectFirst, otherwise updated rows are reported as \c "verified" since rows are updated unconditionally with other the upsert strategy codes
        - \c "unchanged": the number of rows unchanged; this key is returned with @ref SqlUtil::AbstractTable::UpsertSelectFirst,
          @ref SqlUtil::AbstractTable::UpsertInsertOnly, or @ref SqlUtil::AbstractTable::UpsertUpdateOnly, and with any
          strategy for rows with no column to update whose key exists
        - \c "deleted": the number of rows deleted; this can only be returned if \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others is @ref True "True"

        @throw OPTION-ERROR invalid or unsupported option
        @throw COLUMN-ERROR an unknown column was referenced in the hash to be inserted
        @throw UPSERT-ERROR no primary key, unique constraint, or unique index for upsert; not all columns of the unique constraint/index are used in the upsert statement

        @note
        - if \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others is @ref True "True", then every row of the table whose primary key values are not those of an input row is deleted after the input data is iterated, and an empty input deletes every row (see \c SqlUtil::AbstractTable::UpsertOptions "upsert option" \c delete_others for how the values are compared).  This operation is only executed if \c delete_others is @ref True "True" and is expensive for large data sets.
        - this method uses an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object to pipeline the select data to the upsert code; to release the transaction lock acquired by the @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object, a commit() or rollback() action must be executed on the underlying datasource object as in the example above
        - unlike insertFromSelect() and insertFromSelectCommit(), this method processes arbitrary input data and accepts @ref SqlUtil::AbstractTable::UpsertOptions "upsert options"

        @see
        - upsertFromSelect()
        - upsertFromIterator()
        - upsertFromIteratorCommit()
        - upsert()
        - upsertCommit()
        - getUpsertClosure()
    */
    *hash<string, int> upsertFromSelect(AbstractTable t, *hash<auto> sh,
            int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        return upsertFromIteratorIntern(t.getStatement(sh), upsert_strategy, opt - "commit_block");
    }

    #! A legacy @ref SqlUtil::AbstractTable::upsertFromSelect() wrapper
    deprecated *hash<string, int> upsertFromSelectNoCommit(AbstractTable t, *hash<auto> sh,
            int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        return upsertFromIteratorIntern(t.getStatement(sh), upsert_strategy, opt - "commit_block");
    }

    #! @ref SqlUtil::AbstractTable::upsertFromSelect() variant
    deprecated *hash<string, int> upsertFromSelect(Table t, *hash<auto> sh,
            int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        return upsertFromIteratorIntern(t.getStatement(sh), upsert_strategy, opt - "commit_block");
    }

    #! A legacy @ref SqlUtil::AbstractTable::upsertFromSelect() wrapper
    deprecated *hash<string, int> upsertFromSelectNoCommit(Table t, *hash<auto> sh,
            int upsert_strategy = AbstractTable::UpsertAuto, *hash<auto> opt) {
        return upsertFromIteratorIntern(t.getStatement(sh), upsert_strategy, opt - "commit_block");
    }

    #! returns the number of rows in the table
    /** @par Example:
        @code{.py}
int cnt = table.rowCount();
        @endcode

        @return the number of rows in the table

        @note to see if the table is empty or not, use emptyData() as this is much faster than rowCount()

        @see emptyData()
    */
    softint rowCount() {
        prepareCatalogName();
        return ds.selectRow("select count(1) cnt from %s", getSqlName()).cnt;
    }

    #! returns an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments
    /** @par Example:
        @code{.py}
AbstractSQLStatement i = table.getRowIterator(sh);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - the @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object created by a successful call to this method acquires a thread resource for the underlying @ref Qore::SQL::AbstractDatasource "AbstractDatasource" object that must be released by calling @ref Qore::SQL::AbstractDatasource::commit() "commit()" or @ref Qore::SQL::AbstractDatasource::rollback() "rollback()", even if the statement does not acquire any database locks
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used and the calling thread is not already in a transaction, a transaction is started implicitly and rolled back automatically if preparing or executing the statement fails

        @deprecated use getStatement() instead; this method is a legacy alias
    */
    Qore::SQL::AbstractSQLStatement getRowIterator(*hash<auto> sh, *reference<string> sql, *hash<auto> opt) {
        return getStatementIntern(sh, \sql, opt);
    }

    #! returns an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments without executing the statement itself; the statement is only prepared
    /** @par Example:
        @code{.py}
AbstractSQLStatement i = table.getRowIteratorNoExec(sh);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - no transaction thread resources / locks are acquired with this method as the SQL statement is not executed

        @see getRowIterator()

        @deprecated use getStatementNoExec() instead; this method is a legacy alias
    */
    Qore::SQL::AbstractSQLStatement getRowIteratorNoExec(*hash<auto> sh, *reference<string> sql, *hash<auto> opt) {
        return getStatementIntern(sh, \sql, opt, True);
    }

    #! returns an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments
    /** @par Example:
        @code{.py}
AbstractSQLStatement i = table.getRowIterator();
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - the @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object created by a successful call to this method acquires a thread resource for the underlying @ref Qore::SQL::AbstractDatasource "AbstractDatasource" object that must be released by calling @ref Qore::SQL::AbstractDatasource::commit() "commit()" or @ref Qore::SQL::AbstractDatasource::rollback() "rollback()", even if the statement does not acquire any database locks
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used and the calling thread is not already in a transaction, a transaction is started implicitly and rolled back automatically if preparing or executing the statement fails

        @deprecated use getStatement() instead; this method is a legacy alias
    */
    Qore::SQL::AbstractSQLStatement getRowIterator(*hash<auto> sh, *hash<auto> opt) {
        return getStatementIntern(sh, NOTHING, opt);
    }

    #! returns an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments
    /** @par Example:
        @code{.py}
AbstractSQLStatement i = table.getStatement(sh);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - the @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object created by a successful call to this method acquires a thread resource for the underlying @ref Qore::SQL::AbstractDatasource "AbstractDatasource" object that must be released by calling @ref Qore::SQL::AbstractDatasource::commit() "commit()" or @ref Qore::SQL::AbstractDatasource::rollback() "rollback()", even if the statement does not acquire any database locks
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used and the calling thread is not already in a transaction, a transaction is started implicitly and rolled back automatically if preparing or executing the statement fails

        @see getStatementNoExec()

        @since %SqlUtil 1.5
    */
    Qore::SQL::AbstractSQLStatement getStatement(*hash<auto> sh, *reference<string> sql, *hash<auto> opt) {
        return getStatementIntern(sh, \sql, opt);
    }

    #! returns an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments
    /** @par Example:
        @code{.py}
AbstractSQLStatement i = table.getStatement();
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - the @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object created by a successful call to this method acquires a thread resource for the underlying @ref Qore::SQL::AbstractDatasource "AbstractDatasource" object that must be released by calling @ref Qore::SQL::AbstractDatasource::commit() "commit()" or @ref Qore::SQL::AbstractDatasource::rollback() "rollback()", even if the statement does not acquire any database locks
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used and the calling thread is not already in a transaction, a transaction is started implicitly and rolled back automatically if preparing or executing the statement fails

        @see getStatementNoExec()

        @since %SqlUtil 1.5
    */
    Qore::SQL::AbstractSQLStatement getStatement(*hash<auto> sh, *hash<auto> opt) {
        return getStatementIntern(sh, NOTHING, opt);
    }

    #! returns a result hash including an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments
    /** @par Example:
        @code{.py}
hash<SqlResultInfo> info = table.getStatementWithInfo(sh);
        @endcode

        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return the result info hash; the \c result key will hold an
        @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select
        statement matching the arguments

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key
          columns will be used for the \c "orderby" option automatically
        - the @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object created by a successful call to this
          method acquires a thread resource for the underlying @ref Qore::SQL::AbstractDatasource "AbstractDatasource"
          object that must be released by calling @ref Qore::SQL::AbstractDatasource::commit() "commit()" or
          @ref Qore::SQL::AbstractDatasource::rollback() "rollback()", even if the statement does not acquire any
          database locks
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used and the calling thread
          is not already in a transaction, a transaction is started implicitly and rolled back automatically if
          preparing or executing the statement fails

        @see getStatementNoExecWithInfo()

        @since %SqlUtil 1.7
    */
    hash<SqlResultInfo> getStatementWithInfo(*hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = getStatementIntern(select_hash, \rv.sql, opt, False, \rv.args);
        return rv;
    }

    #! returns an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments without executing the statement itself; the statement is only prepared
    /** @par Example:
        @code{.py}
AbstractSQLStatement i = table.getStatementNoExec(sh);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - no transaction thread resources / locks are acquired with this method as the SQL statement is not executed

        @see getStatement()

        @since %SqlUtil 1.5
    */
    Qore::SQL::AbstractSQLStatement getStatementNoExec(*hash<auto> sh, *reference<string> sql, *hash<auto> opt) {
        return getStatementIntern(sh, \sql, opt, True);
    }

    #! returns a result hash including an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments without executing the statement itself; the statement is only prepared
    /** @par Example:
        @code{.py}
hash<SqlResultInfo> info = table.getStatementNoExecWithInfo(sh);
        @endcode

        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return the result info hash; the \c result key will hold an
        @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select
        statement matching the arguments

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key
          columns will be used for the \c "orderby" option automatically
        - no transaction thread resources / locks are acquired with this method as the SQL statement is not executed

        @see getStatementNoExecWithInfo()

        @since %SqlUtil 1.7
    */
    hash<SqlResultInfo> getStatementNoExecWithInfo(*hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = getStatementIntern(select_hash, \rv.sql, opt, True, \rv.args);
        return rv;
    }

    #! returns an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments without executing the statement itself; the statement is only prepared
    /** @par Example:
        @code{.py}
AbstractSQLStatement i = table.getStatement();
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return an @ref Qore::SQL::AbstractSQLStatement "AbstractSQLStatement" object that will iterate the results of a select statement matching the arguments

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - no transaction thread resources / locks are acquired with this method as the SQL statement is not executed

        @see getStatement()

        @since %SqlUtil 1.5
        */
    Qore::SQL::AbstractSQLStatement getStatementNoExec(*hash<auto> sh, *hash<auto> opt) {
        return getStatementIntern(sh, NOTHING, opt, True);
    }

    # the statement of the getStatement*() methods, which check their caller; private:internal: it is not part of the
    # drivers' contract, and a subclass that code declared itself (also code without a sandbox that may not access a
    # database) does not call it on an object that it was lent (qore#8947)
    private:internal Qore::SQL::AbstractSQLStatement getStatementIntern(*hash<auto> sh, *reference<string> sql,
            *hash<auto> opt, *bool no_exec, *reference<softlist<auto>> args) {
        validateOptionsIntern("OPTION-ERROR", getSelectOptions(), \sh);

        sql = getSelectSqlStringIntern(sh, \args, opt);

        bool rollback_on_error = False;
        if (!no_exec && (sh.forupdate || sh.forshare)) {
            rollback_on_error = !ds.currentThreadInTransaction();
            if (rollback_on_error) {
                ds.beginTransaction();
            }
        }
        on_error if (rollback_on_error) {
            ds.rollback();
        }

        AbstractSQLStatement stmt = ds.getSQLStatement();
        stmt.prepare(sql);
        if (no_exec) {
            if (args) {
                stmt.bindArgs(args);
            }
        } else {
            execData(stmt, opt, args);
        }

        return stmt;
    }

    #! returns a hash representing the row in the table that matches the argument hash
    /** @par Example:
        @code{.py}
*hash<auto> h = table.selectRow(sh);
        @endcode

        If more than one row would be returned an exception is raised

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return a hash representing the row in the table that matches the argument hash; if more than one row would be returned an exception is raised

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint
        @throw DBI-SELECT-ROW-ERROR more than 1 row retrieved from the server

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used, then after a successful select operation, the calling thread will own the thread transaction lock
    */
    *hash<auto> selectRow(*hash<auto> sh, *reference<string> sql, *hash<auto> opt) {
        return selectRowIntern(sh, \sql, opt);
    }

    private *hash<auto> selectRowIntern(*hash<auto> sh, *reference<string> sql, *hash<auto> opt,
            *reference<softlist<auto>> args) {
        validateOptionsIntern("OPTION-ERROR", getSelectOptions(), \sh);
        # check data callback options if any
        validateOptionsIntern("OPTION-ERROR", getSqlDataCallbackOptions(), \opt);

        sql = getSelectSqlStringIntern(sh, \args, opt);

        if (opt.sqlarg_callback) {
            opt.sqlarg_callback(sql, args);
        }

        bool rollback_on_error = False;
        if (sh.forupdate || sh.forshare) {
            rollback_on_error = !ds.currentThreadInTransaction();
            if (rollback_on_error)
                ds.beginTransaction();
        }
        on_error if (rollback_on_error)
            ds.rollback();
        return ds.vselectRow(sql, args);
    }

    #! returns a hash with a result representing the row in the table that matches the argument hash; if more than one row would be returned an exception is raised
    /** @par Example:
        @code{.py}
hash<SqlResultInfo> info = table.selectRowWithInfo(sh);
        @endcode

        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return an info hash; the \c result key will contain a hash representing the row in the table that matches the
        argument hash; if more than one row would be returned an exception is raised

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint
        @throw DBI-SELECT-ROW-ERROR more than 1 row retrieved from the server

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key
          columns will be used for the \c "orderby" option automatically
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used, then after a successful select
          operation, the calling thread will own the thread transaction lock

        @since SqlUTil 1.7
    */
    hash<SqlResultInfo> selectRowWithInfo(*hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = selectRowIntern(select_hash, \rv.sql, opt, \rv.args);
        return rv;
    }

    #! returns a list of hashes representing the rows in the table that match the argument hash
    /** @par Example:
        @code{.py}
*list<auto> l = table.selectRows(sh);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return a list of hashes representing the rows in the table that match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key
          columns will be used for the \c "orderby" option automatically
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used, then after a successful select
          operation, the calling thread will own the thread transaction lock
    */
    *list<auto> selectRows(*hash<auto> sh, *reference<string> sql, *hash<auto> opt) {
        return selectRowsIntern(sh, \sql, opt);
    }

    private *list<auto> selectRowsIntern(*hash<auto> sh, *reference<string> sql, *hash<auto> opt,
            *reference<softlist<auto>> args) {
        validateOptionsIntern("OPTION-ERROR", getSelectOptions(), \sh);
        # check data callback options if any
        validateOptionsIntern("OPTION-ERROR", getSqlDataCallbackOptions(), \opt);

        sql = getSelectSqlStringIntern(sh, \args, opt);

        if (opt.sqlarg_callback)
            opt.sqlarg_callback(sql, args);

        bool rollback_on_error = False;
        if (sh.forupdate || sh.forshare) {
            rollback_on_error = !ds.currentThreadInTransaction();
            if (rollback_on_error)
                ds.beginTransaction();
        }
        on_error if (rollback_on_error)
            ds.rollback();

        return ds.vselectRows(sql, args);
    }

    #! returns a hash with a result key assigned to a list of hashes representing the rows in the table that match the argument hash
    /** @par Example:
        @code{.py}
hash<SqlResultInfo> info = table.selectRowsWithInfo(sh);
        @endcode

        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return an info hash; the \c result key will contain a list of hashes representing the rows in the table that
        match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key
          columns will be used for the \c "orderby" option automatically
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used, then after a successful select
          operation, the calling thread will own the thread transaction lock

        @since Qorus 1.7
    */
    hash<SqlResultInfo> selectRowsWithInfo(*hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = selectRowsIntern(select_hash, \rv.sql, opt, \rv.args);
        return rv;
    }

    #! returns a hash of lists representing the columns and rows in the table that match the argument hash
    /** @par Example:
        @code{.py}
*hash h = table.select(sh);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return a hash of lists representing the columns and rows in the table that match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used, then after a successful select operation, the calling thread will own the thread transaction lock
    */
    *hash<auto> select(*hash<auto> sh, *reference<string> sql, *hash<auto> opt) {
        return selectIntern(sh, \sql, opt);
    }

    private *hash<auto> selectIntern(*hash<auto> sh, *reference<string> sql, *hash<auto> opt, *reference<softlist<auto>> args) {
        validateOptionsIntern("OPTION-ERROR", getSelectOptions(), \sh);

        sql = getSelectSqlStringIntern(sh, \args, opt);

        bool rollback_on_error = False;
        if (sh.forupdate || sh.forshare) {
            rollback_on_error = !ds.currentThreadInTransaction();
            if (rollback_on_error)
                ds.beginTransaction();
        }
        on_error if (rollback_on_error)
            ds.rollback();

        return ds.vselect(sql, args);
    }

    #! returns a hash with a \c result key assigned to a hash of lists representing the columns and rows in the table that match the argument hash
    /** @par Example:
        @code{.py}
hash<SqlResultInfo> info = table.selectWithInfo(sh);
        @endcode

        @param select_hash a hash of conditions for the select statement; see
        @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return a hash with the \c result key assigned to a hash of lists representing the columns and rows in the
        table that match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key
          columns will be used for the \c "orderby" option automatically
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used, then after a successful select
          operation, the calling thread will own the thread transaction lock

        @since Qorus 1.7
    */
    hash<SqlResultInfo> selectWithInfo(*hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = selectIntern(select_hash, \rv.sql, opt, \rv.args);
        return rv;
    }

    #! returns a hash representing the row in the table that matches the argument hash; if more than one row would be returned an exception is raised
    /** @par Example:
        @code{.py}
*hash h = table.selectRow(sh);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return a hash representing the row in the table that matches the argument hash; if more than one row would be returned an exception is raised

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint
        @throw DBI-SELECT-ROW-ERROR more than 1 row retrieved from the server

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used, then after a successful select operation, the calling thread will own the thread transaction lock
    */
    *hash<auto> selectRow(*hash<auto> sh, *hash<auto> opt) {
        return selectRowIntern(sh, NOTHING, opt);
    }

    #! returns a list of hashes representing the rows in the table that match the argument hash
    /** @par Example:
        @code{.py}
*list l = table.selectRows(sh);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return a list of hashes representing the rows in the table that match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used, then after a successful select operation, the calling thread will own the thread transaction lock
    */
    *list<auto> selectRows(*hash<auto> sh, *hash<auto> opt) {
        return selectRowsIntern(sh, NOTHING, opt);
    }

    #! returns a hash of lists representing the columns and rows in the table that match the argument hash
    /** @par Example:
        @code{.py}
*hash h = table.select(sh);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return a hash of lists representing the columns and rows in the table that match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
        - if the \c forupdate or \c forshare @ref select_option_hash "select option" is used, then after a successful select operation, the calling thread will own the thread transaction lock
    */
    *hash<auto> select(*hash<auto> sh, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getSelectOptions(), \sh);
        # check data callback options if any
        validateOptionsIntern("OPTION-ERROR", getSqlDataCallbackOptions(), \opt);

        list<auto> args;
        string sql = getSelectSqlStringIntern(sh, \args, opt);

        if (opt.sqlarg_callback)
            opt.sqlarg_callback(sql, args);

        bool rollback_on_error = False;
        if (sh.forupdate || sh.forshare) {
            rollback_on_error = !ds.currentThreadInTransaction();
            if (rollback_on_error)
                ds.beginTransaction();
        }
        on_error if (rollback_on_error)
            ds.rollback();

        return ds.vselect(sql, args);
    }

    #! returns the SQL string to be executed corresponding to the argument hash with an output parameter for the select bind arguments
    /** @par Example:
        @code{.py}
list<auto> args;
string sql = table.getSelectSql(sh, \args);
        @endcode

        @param sh a hash of conditions for the select statement; see @ref select_option_hash "select option hash" for information about this argument
        @param args an optional reference to a list for any bind arguments

        @return the SQL that can be used to execute a select on the database corresponding to the arguments; the select bind arguments are returned in an output parameter

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and \c 'offset' does not match any unique constraint

        @note
        - the select string is specific to the arguments passed (for example @ref null arguments will have clauses like 'is null')
        - if \c "offset" is supplied and no \c "orderby" is supplied, then if any primary key exists, the primary key columns will be used for the \c "orderby" option automatically
    */
    string getSelectSql(*hash<auto> sh, *reference<list<auto>> args) {
        validateOptionsIntern("OPTION-ERROR", getSelectOptions(), \sh);
        args = ();
        return getSelectSqlStringIntern(sh, \args);
    }

    bool testMatchAnyUnique(softlist<auto> cols) {
        if (matchAnyUniqueIntern(cols)) {
            return True;
        }
        return any $1.unique && $1.columns.partialMatchKeys(cols), indexes.iterator();
    }

    #! Returns True if this DB requires the orderby columns to match a unique
    #! key (PK / unique constraint / unique index) when used with offset+limit.
    /** Pure determinism guard — no DB rejects non-unique orderby+offset+limit
        at the SQL level; the check exists so pagination across pages doesn't
        silently mis-order rows that share an orderby key.  Strict callers
        should opt in via the
        @ref select_option_orderby "orderby_no_unique" select option (default: False — i.e. require
        uniqueness) or override this method in a DB-specific subclass.

        Default returns True (current behavior preserved); DB-specific
        subclasses should override to False only when they have a meaningful
        reason to skip the check (e.g., the caller has accepted that
        pagination across orderby ties may be non-deterministic).

        @since SqlUtil 1.10
    */
    bool requireUniqueOrderByWithOffsetLimit() {
        return True;
    }

    *AbstractUniqueConstraint matchAnyUnique(softlist<auto> cols) {
        # Option C (qore#9562): borrowers of a lent Table may read its description; callers whose sandbox refuses SQL
        # text get a deep copy (qore#9135)
        return getDescriptionForCaller(matchAnyUniqueIntern(cols));
    }

    #! matchAnyUnique() without the check of the caller, for the library's own use of the description (qore#8977)
    private:internal *AbstractUniqueConstraint matchAnyUniqueIntern(softlist<auto> cols) {
        if (!manual) {
            getPrimaryKeyUnlocked();
        }

        if (!primaryKey.empty() && primaryKey.partialMatchKeys(cols)) {
            return primaryKey;
        }

        if (!manual) {
            getConstraintsUnlocked();
        }

        foreach AbstractConstraint c in (constraints.iterator()) {
            if (c instanceof AbstractUniqueConstraint) {
                AbstractUniqueConstraint uk = c;
                if (uk.partialMatchKeys(cols))
                    return uk;
            }
        }
    }

    #! Returns the text of a comment or hint of a select, which is written into an SQL comment (qore#6574)
    /** The text cannot end the comment (\c "*" followed by \c "/") or open another one (\c "/" followed by \c "*",
        as comments nest in some databases), and cannot have the placeholder character \c "%", as some database
        drivers (ex: sqlite3) read placeholders in comments; a text with any of them is refused, as is a text with a
        NUL character.  A single or double quote in the text must be closed in it (a quoted text in it, in which a
        doubled quote is a quote character, as in SQL)

        @throw OPTION-ERROR the text has a character or a character sequence that is not allowed in a comment, or
        a quote that is not closed in it
    */
    private static string checkCommentText(string option, string text) {
        if (text.find("*/") >= 0 || text.find("/*") >= 0 || text.find("\0") >= 0 || text.find("%") >= 0) {
            throw "OPTION-ERROR", sprintf("the %y select option cannot contain the character sequences \"/*\" or "
                "\"*/\", the placeholder character \"%%\", or a NUL character, as it is written into an SQL comment",
                option);
        }
        # a quote opens a quoted text that the same quote closes; a doubled quote in it closes it and opens another
        *string quote;
        foreach string c in (text =~ x/(['"])/g) {
            if (!exists quote) {
                quote = c;
            } else if (c == quote) {
                remove quote;
            }
        }
        if (exists quote) {
            throw "OPTION-ERROR", sprintf("the %y select option cannot contain a quote (%s) that is not closed in it, "
                "as it is written into an SQL comment", option, quote);
        }
        return text;
    }

    # "into" is the table name of a select into (a create-as-select on SQL Server), written after the select list of the
    # select that gives the rows
    private string getSelectSqlStringIntern(*hash<auto> qh, reference<list<auto>> args, *hash<auto> opt,
            *string into) {
        if (!columns) {
            l.lock();
            on_exit l.unlock();
            getColumnsUnlocked();
        } else {
            prepareCatalogName();
        }

        # issue #3544: a recursive query selects from its common table expression
        if (exists qh.recursive) {
            return getRecursiveSelectSqlIntern(qh, \args, opt);
        }

        # we first get column & table info in case we are referencing a table through a synonym
        # so the getSelectSqlName() will refer to the proper schema owner
        return getSelectSqlStringIntern(qh, getSelectSqlName(qh), \args, NOTHING, opt, NOTHING, into);
    }

    #! Returns the select list of a select, and the SQL of each of its columns without its alias in \a coll
    /** The columns of a superquery are added to \a subquery_column_map; split from getSelectSqlStringIntern(), whose
        AOT code was too large (qore#9336)
    */
    private:internal string getSelectColumnListIntern(reference<hash<QueryInfo>> info,
            reference<*hash<string, bool>> subquery_column_map, reference<list<auto>> coll) {
        if (!info.query_hash.columns) {
            return "*";
        }
        # column expressions
        list<auto> ce = ();
        foreach auto cv in (info.query_hash.columns) {
            switch (cv.typeCode()) {
                case NT_STRING: {
                    int arg_start = info.args.size();
                    string cn = getColumnNameIntern(\info, cv);
                    if (info.args.size() > arg_start) {
                        info.select_column_args{coll.size()} = info.args[arg_start..];
                    }
                    if (info.query_hash.superquery) {
                        subquery_column_map{cv} = True;
                    }
                    ce += cn;
                    coll += cn;
                    break;
                }

                case NT_HASH: {
                    if ((cv instanceof hash<DataProviderExpression>)
                        || (cv instanceof hash<DataProviderFieldReference>)) {
                        int arg_start = info.args.size();
                        string val = getExpressionArg(\info, ER_Field, cv, AbstractDataProviderTypeMap."any");
                        if (info.args.size() > arg_start) {
                            info.select_column_args{coll.size()} = info.args[arg_start..];
                        }
                        ce += val;
                        coll += AbstractTable::getSelectExpressionWithoutAliasIntern(info, cv) ?? val;
                    } else {
                        if (!cv.cop)
                            throw "SELECT-ERROR", sprintf("%s: missing column operator in \"columns\" hash element "
                                "%d/%d; the \"columns\" select option must be assigned to a list of strings giving "
                                "the column names or a list of column operator hashes as returned from column "
                                "operator functions; this element is missing hash key \"cop\" giving the column "
                                "operator; keys provided: %s", getDesc(), $# + 1, info.query_hash.columns.lsize(),
                                DataProvider::AbstractDataProvider::getErrorNames(cv.keys()));
                        try {
                            int arg_start = info.args.size();
                            string expr;
                            string val = doColumnOperatorIntern(\info, cv, \expr);
                            if (info.args.size() > arg_start) {
                                info.select_column_args{coll.size()} = info.args[arg_start..];
                            }
                            ce += val;
                            coll += expr;
                        } catch (hash<ExceptionInfo> ex) {
                            # rethrow exception with additional contextual information
                            rethrow ex.err, sprintf("%s: %s: in \"columns\" hash element %d/%d: %s", get_ex_pos(ex),
                                getName(), $# + 1, info.query_hash.columns.lsize(), ex.desc), ex.arg;
                        }
                        if (info.query_hash.superquery && cv.cop == COP_AS && cv.arg) {
                            subquery_column_map{cv.arg} = False;
                            # an alias given as a delimited identifier (issue #2163) is also known by its name
                            *string name = getDelimitedAliasName(cv.arg);
                            if (exists name) {
                                subquery_column_map{name} = False;
                            }
                        }
                    }
                    break;
                }

                default:
                    throw "SELECT-ERROR", sprintf("%s: don't know how to parse argument type %y (value: %s) in "
                        "column list, expecting \"string\" or \"hash\"", getDesc(), cv.type(),
                        DataProvider::AbstractDataProvider::getErrorValue(cv));
            }
        }
        return foldl $1 + ", " + $2, ce.iterator();
    }

    #! Returns the SQL of a join of a select; split from getSelectSqlStringIntern(), whose AOT code was too large
    #! (qore#9336)
    private:internal string getSelectJoinSqlIntern(reference<hash<QueryInfo>> info, auto js) {
        hash jh;
        if (js.typeCode() == NT_HASH)
            jh = js;
        else if (js instanceof AbstractTable)
            jh.table = js;
        else if (js instanceof Table)
            jh.table = js.getTable();
        else
            throw "SELECT-ERROR", sprintf("%s: don't know how to process join element of type %y; expecting a "
                "join hash, an AbstractTable object, or a Table object", getDesc(), js.type());

        # the policy of the caller for a table object (qore#8947)
        AbstractTable t = getSubtableFromObject(jh.table);
        t.describeIntern();

        string an = jh.alias ? getSqlIdentifier(jh.alias) : t.getSqlName();

        AbstractTable jt;
        if (jh.ta) {
            # a table or alias that is not valid in its encoding is not known: a UTF-16 one raised
            # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
            if (DataProvider::AbstractDataProvider::isEncodingInvalid(jh.ta) || !info.join_map{jh.ta})
                throw "SELECT-ERROR", sprintf("%s: can't join with unknown table/alias %s; known tables/aliases: "
                    "%s", getDesc(), getErrorNameValue(jh.ta),
                    DataProvider::AbstractDataProvider::getErrorNames((getName(),) + keys info.join_map));
            jt = info.join_map{jh.ta};
        } else {
            jt = self;
        }

        # set join table name
        string jtn;

        if (jt != self) {
            if (!jt.primaryKey) {
                jt.getPrimaryKeyIntern();
            }
            if (!jt.foreignConstraints) {
                jt.getForeignConstraintsIntern();
            }
            jtn = getSqlIdentifier(jh.ta);
        } else {
            if (!primaryKey) {
                getPrimaryKeyIntern();
            }
            if (!foreignConstraints) {
                getForeignConstraintsIntern();
            }
            jtn = info.query_hash.alias ? getSqlIdentifier(info.query_hash.alias) : getSqlName();
        }

        # create "join on" clause
        # the join clause expression list
        list<string> jel = ();
        if (jh.jcols) {
            if (jh.jcols.typeCode() != NT_HASH)
                throw "SELECT-ERROR", sprintf("%s: join clause error; expecting a hash assigned to the \"jcols\" "
                    "key; got %y instead", getDesc(), jh.jcols.type());
            HashIterator i(jh.jcols);
            while (i.next()) {
                string key = i.getKey();
                auto value = i.getValue();
                if (!jt.columns.hasKey(key))
                    throw "SELECT-ERROR", sprintf("%s: cannot join on unknown column %y.%s; known columns: %y",
                        getDesc(), jt.getMessageName(), DataProvider::AbstractDataProvider::getErrorName(key),
                        jt.columns.keys());
                # issue #738: a column operator applied to columns of the joined table
                if (value.typeCode() == NT_HASH) {
                    jel += sprintf("%s.%s = %s", jtn, jt.getColumnSqlName(key),
                        getJoinColumnOperatorIntern(\info, t, an, key, value));
                    continue;
                }
                if (value.typeCode() != NT_STRING) {
                    throw "SELECT-ERROR", sprintf("%s: join clause error; the join column for column %y.%y must "
                        "be a column name of %y or a column operator hash; got type %y instead", getDesc(),
                        jt.getMessageName(), key, t.getMessageName(), value.type());
                }
                # a column that is not valid in its encoding is not known: a UTF-16 one raised
                # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
                if (DataProvider::AbstractDataProvider::isEncodingInvalid(value) || !t.describeIntern().hasKey(value))
                    throw "SELECT-ERROR", sprintf("%s: cannot join on unknown column %y.%s; known columns: %y",
                        getDesc(), t.getMessageName(), DataProvider::AbstractDataProvider::getErrorName(value),
                        t.columns.keys());
                jel += sprintf("%s.%s = %s.%s", jtn, jt.getColumnSqlName(key), an, t.getColumnSqlName(value));
            }
        } else {
            *hash<string, string> fkh;
            if (!jt.primaryKey.empty()) {
                # see if there is a foreign constraint from table -> pk of self
                fkh = t.getForeignConstraintsIntern().findConstraintColumnMapOn(jt.name, jt.primaryKey.keys());
                if (fkh) {
                    HashIterator i(fkh);
                    while (i.next()) {
                        jel += sprintf("%s.%s = %s.%s", jtn, jt.getColumnSqlName(i.getKey()), an,
                            t.getColumnSqlName(i.getValue()));
                    }
                }
            }
            if (!fkh) {
                # see if there is a foreign constraint in self -> pk of table
                if (!jt.foreignConstraints.empty()) {
                    AbstractPrimaryKey pk = t.getPrimaryKeyIntern();
                    if (!pk.empty()) {
                        fkh = jt.foreignConstraints.findConstraintColumnMapOn(t.getName(), pk.keys());
                        if (fkh) {
                            HashIterator i(fkh);
                            while (i.next()) {
                                jel += sprintf("%s.%s = %s.%s", jtn, jt.getColumnSqlName(i.getValue()), an,
                                    t.getColumnSqlName(i.getKey()));
                            }
                        }
                    }
                }

                if (!fkh)
                    throw "SELECT-ERROR", sprintf("%s: cannot perform a %s join from %s on %s without a column "
                        "specification since neither table has a foreign constraint on the primary key of the "
                        "other table", getDesc(), jh.jop, jt.getMessageName(), t.getMessageName());
            }
        }

        # process any additional join conditions
        if (jh.cond) {
            hash<QueryInfo> join_info = <QueryInfo>{
                "table": t,
                "join_map": info.join_map,
                "column_prefix": an,
                "pseudo_column_map": info.pseudo_column_map,
                "pseudo_column_args": info.pseudo_column_args,
                "pseudo_column_kind": info.pseudo_column_kind,
                # include reference data
                "expression_map": info.expression_map,

                # backwards-compatibility; wop_or() is not supported in the conditions of a join
                "where_operator_map": info.where_operator_map - OP_OR,
                "column_operator_map": info.column_operator_map,

                "args": info.args,
            };
            on_success info.args = join_info.args;
            # the condition names columns of the joined table (or any table alias in the join)
            jel += t.getWhereClauseListIntern(\join_info, jh.cond, an);
        }

        return sprintf(" %s join %s%s on (%s)", JopMap{jh.jop}, t.getSelectSqlName(jh.opt),
            jh.alias ? (" " + getSqlIdentifier(jh.alias)) : "", (foldl $1 + " and " + $2, jel));
    }

    # column & table information must be retrieved before calling this method
    private string getSelectSqlStringIntern(*hash<auto> qh, string from, reference<list<auto>> args,
            *hash<string, bool> subquery_column_map, *hash<auto> opt, *hash<auto> pseudo_column_map, *string into) {
        hash<QueryInfo> info = <QueryInfo>{
            "table": self,
            # make sure query_hash stays "hash<auto>"
            "query_hash": {} + qh,
            "subquery_column_map": subquery_column_map,
            "query_options": opt,
            "pseudo_column_map": pseudo_column_map ?? ({} + getPseudoColumnHash()),
            "expression_map": getExpressionMap(),

            # backwards-compatibility
            "where_operator_map": getWhereOperatorMap(),
            "column_operator_map": getColumnOperatorMap(),
            "args": args ?? (),
        };
        on_success args = info.args;

        # issue #3544: a recursive query is a select of its own, which cannot be a superquery
        if (exists info.query_hash.recursive) {
            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the \"recursive\" select option can only be given in the "
                "select option hash of a select, not in a superquery", getDesc());
        }

        # issue #2961: the set operators combine this select with other selects; the ordering and paging options
        # apply to the combined result, which is selected from as a superquery
        *list<string> setop_keys = map $1, keys info.query_hash, SetOperatorSql{$1};
        if (setop_keys) {
            prepareSetOperationsIntern(\info);
        }

        if (info.query_hash.forshare) {
            if (info.query_hash.forupdate || info.query_hash.forupdate_no_key || info.query_hash.superquery) {
                throw "OPTION-ERROR", "forshare cannot be combined with forupdate, forupdate_no_key, or superquery";
            }
            if (!supportsSharedRowLocks()) {
                throw "FORSHARE-NOT-SUPPORTED",
                    sprintf("%s: database driver %y does not support shared row locks (\"forshare\" select option)",
                        getDesc(), ds.getDriverName());
            }
        }

        if (info.query_hash.forupdate_no_key) {
            if (!info.query_hash.forupdate || info.query_hash.superquery) {
                throw "OPTION-ERROR", "forupdate_no_key requires forupdate and does not support superquery";
            }
            if (!supportsNonKeyUpdateLocks()) {
                throw "NONKEY-UPDATE-LOCK-NOT-SUPPORTED",
                    sprintf("%s: database driver %y does not support non-key update locks", getDesc(), ds.getDriverName());
            }
        }

        # the lock wait of a locking select (since SqlUtil 3.11.0)
        *hash<auto> lock_wait;
        if (exists info.query_hash.lock_wait) {
            lock_wait = checkLockWaitIntern(info.query_hash);
        }

        if (exists info.query_hash.offset) {
            if (!info.query_hash.orderby) {
                # use primary key by default
                getPrimaryKeyUnlocked();
                if (!primaryKey.empty()) {
                    info.query_hash.orderby = primaryKey.keys();
                } else {
                    throw "SELECT-ERROR", sprintf("%s: select 'offset' supplied (%d) but no 'orderby' and the table "
                        "has no primary key", getDesc(), info.query_hash.offset);
                }
            }
            if (!info.query_hash.limit) {
                throw "SELECT-ERROR", sprintf("%s: select 'offset' supplied (%d) without limit (%s)", getDesc(),
                    info.query_hash.offset,
                    DataProvider::AbstractDataProvider::getErrorValue(info.query_hash{"offset", "limit", "orderby"}));
            }
        }
        # do not overwrite args; could be used in a subquery
        if (!exists args) {
            args = ();
        }

        # resolve any table names in joins first
        map info.query_hash.join{$1.key}.table = getSubtableFromString($1.value.table, opt),
            info.query_hash.join.pairIterator(), $1.value.table.typeCode() == NT_STRING;

        # make a hash of aliases to tables when using joins
        info.join_map = cast<hash<string, AbstractTable>>(
            map {$1.alias ?? $1.table.getName() : $1.table}, info.query_hash.join.iterator()
        );

        # issue #1909: add an alias for the main table if present
        if (info.query_hash.alias) {
            if (info.join_map{info.query_hash.alias}) {
                throw "SELECT-ERROR", sprintf("alias %s provided for the main table is also used in a join clause; "
                    "known aliases in joins: %s",
                    DataProvider::AbstractDataProvider::getErrorName(info.query_hash.alias),
                    DataProvider::AbstractDataProvider::getErrorValue(
                        (map {$1.key: $1.value.getName()}, info.join_map.pairIterator())));
            }
            info.join_map{info.query_hash.alias} = self;
        }

        # if we have a "superquery" argument, then we need to track which columns are in this subquery in
        # subquery_column_map

        # make query
        # the SQL of each column of the select list without its alias, for the numeric references of "groupby" and
        # "orderby", which stand for the expression of the column
        list<auto> coll = ();
        string cstr = getSelectColumnListIntern(\info, \subquery_column_map, \coll);

        # the select list is kept for a driver that makes another select with it (ex: a locked page on Oracle)
        info.select_list = cstr;
        # the rows of a superquery are given by the superquery, and those of a set operation by a select from it
        string sql = sprintf("select %s%s from %s", cstr, exists into && !info.query_hash.superquery && !setop_keys
            ? " into " + into : "", getFromIntern(from, info.query_hash));
        if (info.query_hash.alias) {
            sql += " " + getSqlIdentifier(info.query_hash.alias);
        }

        # process join specifications
        foreach auto js in (info.query_hash.join.iterator()) {
            sql += getSelectJoinSqlIntern(\info, js);
        }

        getSelectWhereSqlIntern(\info, \sql);

        if (info.query_hash.groupby) {
            list ce = getGroupByListUnlocked(\info, coll);
            sql += " group by " + (foldl $1 + ", " + $2, ce.iterator());
        }

        if (info.query_hash.having) {
            list<auto> hl = ();

            HashIterator i(info.query_hash.having);
            while (i.next()) {
                string key = i.getKey();
                auto value = i.getValue();
                if (value.typeCode() != NT_LIST) {
                    throw "SELECT-ERROR", sprintf("%s: expecting a list<auto> argument to the \"having\" condition "
                        "for column %s; got type %y instead (value: %s)", getDesc(),
                        DataProvider::AbstractDataProvider::getErrorName(key),
                        value.type(), DataProvider::AbstractDataProvider::getErrorValue(value));
                }
                if (value[0].typeCode() != NT_STRING) {
                    throw "SELECT-ERROR", sprintf("%s: expecting a string argument to the \"having\" condition in "
                        "the first position giving the column operator code for column %s; got type %y instead "
                        "(value: %s)", getDesc(), DataProvider::AbstractDataProvider::getErrorName(key),
                        value[0].type(), DataProvider::AbstractDataProvider::getErrorValue(value[0]));
                }
                int col_arg_start = info.args.size();
                *hash<auto> psch_copy = info.pseudo_column_map;
                string cve = getColumnExpressionIntern(\info, key);
                *list<auto> cve_args = info.args.size() > col_arg_start ? info.args[col_arg_start..] : NOTHING;
                string hstr = doColumnOperatorIntern(\info, value[0], NOTHING, cve, key);
                replayColumnOperatorArgsIntern(\info, value[0], NOTHING, cve_args);
                if (psch_copy != info.pseudo_column_map) {
                    throw "HAVING-ERROR", sprintf("%s: cannot use column operator functions in the having clause "
                        "with column alias specifications", getDesc());
                }
                hl += evalWhereExpressionIntern(\info, col_arg_start, hstr, value[1]);
            }
            if (hl) {
                sql += " having " + (foldl $1 + " and " + $2, hl);
            }
        }

        if (info.query_hash.orderby) {
            # process minuses and orderby qualifier hashes to generate
            # "orderbydesc", "orderbydescidx", and "orderbynulls" keys; the direction of each entry is also
            # recorded by its position in the list ("orderbydescidx"), as the SQL that an entry gives is not the
            # name it was given with: a column that is quoted and a column with a table prefix in a join are named
            # otherwise in SQL, so a direction looked up by the SQL was lost
            foreach auto k in (\info.query_hash.orderby) {
                if (k.typeCode() == NT_STRING && k =~ /^-/) {
                    k = k.substr(1);
                    info.query_hash.orderbydesc{k} = True;
                    info.query_hash.orderbydescidx{$#} = True;
                } else if (k.typeCode() == NT_HASH && !k.hasKey("cop")) {
                    # orderby qualifier hash: {"column": ..., "desc": ..., "nulls": ...}
                    if (!k.hasKey("column")) {
                        throw "ORDERBY-ERROR", sprintf("%s: orderby hash missing required \"column\" "
                            "key; got keys: %s", getDesc(), DataProvider::AbstractDataProvider::getErrorNames(keys k));
                    }
                    if (k.desc) {
                        if (k.column.typeCode() == NT_STRING) {
                            info.query_hash.orderbydesc{k.column} = True;
                        }
                        # a column or a column operator: the position in the list
                        info.query_hash.orderbydescidx{$#} = True;
                    }
                    if (k.nulls) {
                        string nv = k.nulls.lwr();
                        if (nv != "first" && nv != "last") {
                            throw "ORDERBY-ERROR", sprintf("%s: invalid \"nulls\" value %y; "
                                "expected \"first\" or \"last\"", getDesc(), k.nulls);
                        }
                        info.query_hash.orderbynulls{$#} = nv;
                    }
                    k = k.column;
                }
            }
            if (info.query_hash.offset || info.query_hash.limit) {
                if (!info.query_hash.orderby) {
                    # use primary key by default
                    getPrimaryKeyUnlocked();
                    if (!primaryKey.empty()) {
                        info.query_hash.orderby = primaryKey.keys();
                    } else {
                        throw "SELECT-ERROR", sprintf("%s: select %y supplied but no 'orderby' and the "
                            "table has no primary key", getDesc(), info.query_hash{"offset", "limit"});
                    }
                } else if (requireUniqueOrderByWithOffsetLimit()
                        && !info.query_hash.orderby_no_unique
                        && !testMatchAnyUnique(info.query_hash.orderby)) {
                    # Determinism guard: if the orderby doesn't include a
                    # unique key, paginated results may shift between pages
                    # for rows sharing an orderby value.  The DB itself
                    # accepts the SQL — this check is a client-side safety
                    # rail.  Bypass via the per-query 'orderby_no_unique'
                    # option, or by overriding requireUniqueOrderByWithOffsetLimit()
                    # in a DB-specific table subclass.
                    throw "SELECT-ERROR", sprintf("%s: 'orderby %s' with 'offset %d', 'limit %d' does not match "
                        "any unique constraint; pass 'orderby_no_unique: True' in the select options to "
                        "accept potentially non-deterministic pagination",
                        getDesc(), DataProvider::AbstractDataProvider::getErrorValue(info.query_hash.orderby),
                        info.query_hash.offset, info.query_hash.limit);
                }

                doSelectOrderByWithOffsetSqlInternImpl(\info, \sql, coll);
            } else {
                doSelectOrderBySqlIntern(\info, \sql, coll);
            }
        } else if (info.query_hash.limit) {
            doSelectLimitOnlyInternImpl(\info, \sql);
        }

        #printf("SQL: %s\nargs: %y\n", sql, args);

        if ((info.query_hash.forupdate || info.query_hash.forshare) && !info.query_hash.superquery) {
            if (info.query_hash.forshare) {
                doForShare(\sql);
            } else if (info.query_hash.forupdate_no_key) {
                doForNonKeyUpdate(\sql);
            } else {
                doForUpdateQueryIntern(info, \sql);
            }
            if (lock_wait) {
                doLockWait(\sql, lock_wait.mode, lock_wait.seconds);
            }
        }

        # issue #4206: splice comments and hints into the SQL query string last, right after the select keyword, where a
        # hint must be, and where no text of the query can be (qore#6574: the first " from " could be in a literal)
        if (info.query_hash.comment || info.query_hash.hint) {
            # a hint is first, as the databases that read hints (Oracle, PostgreSQL with pg_hint_plan) read only the
            # first comment after the select keyword
            string comment;
            if (info.query_hash.hint) {
                comment = sprintf("/*+ %s */ ", AbstractTable::checkCommentText("hint", info.query_hash.hint));
            }
            if (info.query_hash.comment) {
                comment += sprintf("/* %s */ ", AbstractTable::checkCommentText("comment", info.query_hash.comment));
            }
            # every query starts with the select keyword here; any other query would have the comment at its start;
            # keep any driver-inserted leading optimizer hint (ex: Oracle /*+ first_rows(n) */) before a plain comment
            int offset = (sql =~ /^select /) ? 7 : 0;
            if (!info.query_hash.hint && offset == 7) {
                if (*list<string> m = (sql =~ x/^(select (?:\/\*\+.*?\*\/ )+)/s)) {
                    offset = m[0].length();
                }
            }
            splice sql, offset, 0, comment;
        }

        if (setop_keys) {
            sql = doSetOperationsIntern(\info, sql, setop_keys, opt);
            if (exists into && !info.query_hash.superquery) {
                sql = sprintf("select * into %s from (%s) qore_setop_into", into, sql);
            }
        }

        if (info.query_hash.superquery) {
            validateOptionsIntern("OPTION-ERROR", getSelectOptions(), \info.query_hash.superquery);
            if (info.query_hash.superquery.forshare) {
                throw "OPTION-ERROR", "forshare cannot be used in a superquery";
            }
            if (exists info.query_hash.superquery.partition) {
                throw "PARTITION-ERROR", sprintf("%s: the named partition select qualifier cannot be applied to "
                    "a derived superquery table reference", getDesc());
            }
            # the columns of the subquery are known names of the superquery; the map is "hash<auto>", as an alias in
            # the superquery's columns sets its expression in it (issue #6592)
            return getSelectSqlStringIntern(info.query_hash.superquery, sprintf("(%s) subquery", sql), \info.args,
                subquery_column_map, opt, {} + (map {$1: True}, keys info.pseudo_column_map), into);
        }

        return sql;
    }

    #! Prepares a select with set operators: its ordering and paging options are moved to a superquery
    /** The ordering and paging options of a select with set operators apply to the combined result, which is selected
        from as a superquery

        @throw SELECT-ERROR the select has the \c "superquery", \c "forupdate", \c "forupdate_no_key", \c "forshare",
        or \c "lock_wait" option, which cannot be combined with set operators

        @since %SqlUtil 3.11.0
    */
    private prepareSetOperationsIntern(reference<hash<QueryInfo>> info) {
        foreach string opt in ("superquery", "forupdate", "forupdate_no_key", "forshare", "lock_wait") {
            if (info.query_hash{opt}) {
                throw "SELECT-ERROR", sprintf("%s: the %y select option cannot be combined with the set operators "
                    "(%y)", getDesc(), opt, keys info.query_hash{keys SetOperatorSql});
            }
        }
        hash<auto> sq = map {$1.key: $1.value}, info.query_hash{SetOperationResultOptions}.pairIterator(),
            exists $1.value;
        info.query_hash -= SetOperationResultOptions;
        if (sq) {
            info.query_hash.superquery = sq;
        }
    }

    #! Returns the SQL of a select combined with the selects of its set operators
    /** The operators are applied from left to right in the order that the select hash gives them, each to the
        result of the operators before it

        @param info the query information of the select
        @param sql the SQL of the select without its set operators
        @param setop_keys the set operator keys of the select hash, in their order
        @param opt the select options

        @return the SQL of the combined select

        @throw SELECT-ERROR an invalid set operator argument
        @throw DATASOURCE-ERROR a select of another table does not use the same datasource
        @throw SET-OPERATOR-ERROR the database does not support the set operator

        @since %SqlUtil 3.11.0
    */
    private string doSetOperationsIntern(reference<hash<QueryInfo>> info, string sql, list<string> setop_keys,
            *hash<auto> opt) {
        int n = 0;
        foreach string key in (setop_keys) {
            auto v = info.query_hash{key};
            list<auto> operands = v.typeCode() == NT_LIST ? v : (v,);
            if (!operands) {
                throw "SELECT-ERROR", sprintf("%s: the %y select option has no select", getDesc(), key);
            }
            string op_sql = getSetOperatorSql(key);
            foreach auto operand in (operands) {
                if (operand.typeCode() != NT_HASH) {
                    throw "SELECT-ERROR", sprintf("%s: the %y select option expects a select hash or a hash with "
                        "\"table\" and \"select\" keys; got type %y instead", getDesc(), key, operand.type());
                }
                # the table of the select and its select hash
                AbstractTable t = self;
                *hash<auto> sh;
                if (operand.hasKey("table") || operand.hasKey("select")) {
                    if (*hash<auto> other = operand - ("table", "select")) {
                        throw "SELECT-ERROR", sprintf("%s: the %y select option has a hash with unknown keys %s; "
                            "expecting \"table\" and \"select\"", getDesc(), key,
                            DataProvider::AbstractDataProvider::getErrorNames(keys other));
                    }
                    if (exists operand.table) {
                        t = getSetOperandTableIntern(key, operand.table, opt);
                        validateSetOperationDatasource(t, key);
                    }
                    if (exists operand.select && operand.select.typeCode() != NT_HASH) {
                        throw "SELECT-ERROR", sprintf("%s: the \"select\" key of the %y select option expects a "
                            "select hash; got type %y instead", getDesc(), key, operand.select.type());
                    }
                    sh = operand.select;
                } else {
                    sh = operand;
                }
                if (sh) {
                    t.validateOptionsIntern("OPTION-ERROR", t.getSelectOptions(), \sh);
                }
                if (sh.forshare) {
                    throw "SELECT-ERROR", sprintf("%s: a select of the %y select option cannot have the \"forshare\" "
                        "select option", getDesc(), key);
                }
                # issue #3544: the WITH clause of a recursive query is at the start of the statement
                if (exists sh.recursive) {
                    throw "RECURSIVE-QUERY-ERROR", sprintf("%s: a select of the %y select option cannot be a "
                        "recursive query", getDesc(), key);
                }
                string osql = t.getSelectSqlStringIntern(sh, \info.args, opt);
                # a select with ordering or paging, or with set operators of its own, is selected from, as a member
                # of a set operation cannot have them
                if (sh{SetOperationResultOptions} || sh{keys SetOperatorSql}) {
                    osql = sprintf("select * from (%s) qore_setop_r%d", osql, n);
                }
                # the operators are applied from left to right
                if (n) {
                    sql = sprintf("select * from (%s) qore_setop_l%d", sql, n);
                }
                sql += " " + op_sql + " " + osql;
                ++n;
            }
        }
        return sql;
    }

    #! Returns the table of a select of a set operator
    private AbstractTable getSetOperandTableIntern(string key, auto table, *hash<auto> opt) {
        switch (table.typeCode()) {
            case NT_STRING:
                return getSubtableFromString(table, opt);
            case NT_OBJECT:
                # the policy of the caller for a table object (qore#8947)
                if (table instanceof AbstractTable) {
                    return getSubtableFromObject(table);
                }
                if (table instanceof Table) {
                    return getSubtableFromObject(cast<Table>(table).getTable());
                }
                break;
        }
        throw "SELECT-ERROR", sprintf("%s: the \"table\" key of the %y select option expects an AbstractTable or Table "
            "object or a table name; got %y instead", getDesc(), key, table.type());
    }

    #! Returns @ref True if the database supports recursive queries
    /** @return @ref True if the database supports the @ref select_option_recursive "recursive" select option;
        @ref False if a select with it raises \c RECURSIVE-QUERY-ERROR

        @see @ref select_option_recursive

        @since %SqlUtil 3.11.0
    */
    bool supportsRecursiveQueries() {
        return !exists getRecursiveQueryUnsupportedReasonImpl();
    }

    #! Returns the record type of a recursive query
    /** @param recursive the value of the @ref select_option_recursive "recursive" select option
        @param opt optional call options; the \c "tablecode" option is used to resolve table names

        @return the fields of the rows of the common table expression: a column of the anchor that is a column of a
        table, or a @ref SqlUtil::cop_as() "cop_as()" of one, has the type of that column, a
        @ref SqlUtil::cop_cast() "cop_cast()" the type that it gives, a @ref SqlUtil::cop_value() "cop_value()" the
        type of its value, and the depth column is an \c int; the type of any other column is \c auto

        @throw RECURSIVE-QUERY-ERROR invalid recursive query, or the database does not support recursive queries

        @see @ref select_option_recursive

        @since %SqlUtil 3.11.0
    */
    hash<string, AbstractDataField> getRecursiveQueryRecordType(hash<auto> recursive, *hash<auto> opt) {
        if (!columns) {
            l.lock();
            on_exit l.unlock();
            getColumnsUnlocked();
        }
        hash<auto> rq = prepareRecursiveQueryIntern(recursive, opt);
        AbstractTable cte = rq.cte;
        hash<string, AbstractDataField> rv();
        foreach string col in (rq.columns) {
            string key = col.lwr();
            if (col == rq.depth) {
                rv{key} = new QoreDataField(key, "the depth of the row in the recursive query", IntType);
            } else if (rq.typed{col}) {
                rv{key} = cte.getColumnDataField(col);
            } else {
                rv{key} = new QoreDataField(key, "a column of the recursive query", AutoType);
            }
        }
        return rv;
    }

    #! Returns @ref nothing if the database supports recursive queries, otherwise why it does not
    /** The default implementation returns that the driver does not support them; a driver whose database supports
        them overrides it

        @return @ref nothing if the database supports the @ref select_option_recursive "recursive" select option,
        otherwise a description of why it does not, for the message of \c RECURSIVE-QUERY-ERROR

        @since %SqlUtil 3.11.0
    */
    private *string getRecursiveQueryUnsupportedReasonImpl() {
        return sprintf("the %s driver does not support recursive queries", ds.getDriverName());
    }

    #! Returns the SQL keyword(s) that start the WITH clause of a recursive query
    /** @return \c "with recursive" by default; a driver whose database has no \c RECURSIVE keyword overrides it

        @since %SqlUtil 3.11.0
    */
    private string getRecursiveWithSqlImpl() {
        return "with recursive";
    }

    #! Returns @ref True if the database supports \c UNION (without \c ALL) between the anchor and the step of a recursive query
    /** @since %SqlUtil 3.11.0
    */
    private bool recursiveQuerySupportsUnionDistinctImpl() {
        return True;
    }

    #! Returns the largest \c max_depth of a recursive query that the database can run, or @ref nothing if it has no limit
    /** @since %SqlUtil 3.11.0
    */
    private *int getRecursiveQueryMaxDepthLimitImpl() {
    }

    #! Returns the SQL of a recursive query from its WITH clause and the select from its common table expression
    /** The default implementation returns the WITH clause followed by the select; a driver overrides it to add a
        clause for the recursion limit of the database

        @param with_sql the WITH clause, with the common table expression
        @param select_sql the select from the common table expression
        @param rq the prepared recursive query; \c max_depth is the depth limit of the query, if any

        @return the SQL of the recursive query

        @since %SqlUtil 3.11.0
    */
    private string getRecursiveQuerySqlImpl(string with_sql, string select_sql, hash<auto> rq) {
        return with_sql + " " + select_sql;
    }

    #! Returns the SQL of an insert-select whose select is a recursive query
    /** The default implementation places the recursive query after the insert, as in
        <tt>insert into t (c1, c2) with recursive ... select ...</tt>, with the recursion limit clause of
        getRecursiveQuerySqlImpl(); a driver whose database needs the WITH clause or a recursion limit elsewhere
        overrides it

        @param insert_sql the start of the insert, with the target table and its columns
        @param with_sql the WITH clause, with the common table expression
        @param select_sql the select from the common table expression
        @param rq the prepared recursive query; \c max_depth is the depth limit of the query, if any

        @return the SQL of the insert-select

        @since %SqlUtil 3.11.0
    */
    private string getRecursiveInsertSelectSqlImpl(string insert_sql, string with_sql, string select_sql,
            hash<auto> rq) {
        return insert_sql + " " + getRecursiveQuerySqlImpl(with_sql, select_sql, rq);
    }

    #! Returns the SQL of a create-as-select whose select is a recursive query
    /** The default implementation gives the recursive query, with the recursion limit clause of
        getRecursiveQuerySqlImpl(), to getCreateAsSelectSqlImpl(), as in
        <tt>create table t as with recursive ... select ...</tt>; a driver whose database needs the WITH clause or a
        recursion limit elsewhere overrides it

        @param with_sql the WITH clause, with the common table expression
        @param select_sql the select from the common table expression
        @param rq the prepared recursive query; \c max_depth is the depth limit of the query, if any
        @param opt the create-as-select options

        @return the SQL of the create-as-select

        @since %SqlUtil 3.11.0
    */
    private string getRecursiveCreateAsSelectSqlImpl(string with_sql, string select_sql, hash<auto> rq,
            *hash<auto> opt) {
        return getCreateAsSelectSqlImpl(getRecursiveQuerySqlImpl(with_sql, select_sql, rq), opt);
    }

    #! the prefix of the key of the depth limit in the where hash of the step of a recursive query
    /** a disposable unique prefix, which is removed from the column name (see @ref where_clauses)
    */
    const RecursiveDepthWherePrefix = "35440:";

    #! Marks the object as the common table expression of a recursive query
    private:internal setRecursiveCte() {
        recursive_cte = True;
        # the module's own object for the query, which names the common table expression only: the code that the
        # query is made for may use it in the query (qore#8947)
        created_for_confined = False;
    }

    #! Returns the SQL of a recursive query (issue #3544)
    private string getRecursiveSelectSqlIntern(hash<auto> qh, reference<list<auto>> args, *hash<auto> opt) {
        hash<auto> parts = getRecursiveSelectSqlPartsIntern(qh, \args, opt);
        return getRecursiveQuerySqlImpl(parts.with_sql, parts.select_sql, parts.rq);
    }

    #! Returns the parts of the SQL of a recursive query (issues #3544, #6495)
    /** Column information must be retrieved before calling this method

        @return a hash with the following keys:
        - \c with_sql: the WITH clause, with the common table expression
        - \c select_sql: the select from the common table expression
        - \c rq: the prepared recursive query (see prepareRecursiveQueryIntern())
    */
    private hash<auto> getRecursiveSelectSqlPartsIntern(hash<auto> qh, reference<list<auto>> args, *hash<auto> opt,
            *string into) {
        foreach string key in (RecursiveQueryRefusedOptions) {
            if (exists qh{key}) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the %y select option cannot be combined with the "
                    "\"recursive\" select option", getDesc(), key);
            }
        }
        hash<auto> rq = prepareRecursiveQueryIntern(qh.recursive, opt);
        if (!exists args) {
            args = ();
        }
        AbstractTable anchor_table = rq.anchor_table;
        AbstractTable step_table = rq.step_table;
        AbstractTable cte = rq.cte;
        # the values are bound in the order of the SQL: the anchor, the step and the select from the CTE
        string anchor_sql = anchor_table.getSelectSqlStringIntern(rq.anchor, \args, opt);
        string step_sql = step_table.getSelectSqlStringIntern(rq.step, \args, opt);
        string select_sql = cte.getSelectSqlStringIntern(qh - "recursive", cte.getSqlName(), \args, NOTHING, opt,
            NOTHING, into);
        string with_sql = sprintf("%s %s (%s) as (%s %s %s)", getRecursiveWithSqlImpl(), cte.getSqlName(),
            (foldl $1 + ", " + $2, (map cte.getColumnSqlName($1), rq.columns)), anchor_sql,
            rq.union_all ? "union all" : "union", step_sql);
        return {
            "with_sql": with_sql,
            "select_sql": select_sql,
            "rq": rq,
        };
    }

    #! Validates a recursive query and prepares its parts (issue #3544)
    /** @return a hash with the following keys:
        - \c cte: the table object that stands for the common table expression
        - \c name: the name of the common table expression
        - \c columns: the columns of the common table expression, with the depth column, if any
        - \c typed: the columns whose type is known
        - \c anchor_table, \c anchor: the table and the select option hash of the anchor
        - \c step_table, \c step: the table and the select option hash of the step, joined with the common table
          expression
        - \c union_all: @ref True for \c UNION \c ALL
        - \c depth: the depth column, if any
        - \c max_depth: the depth limit, if any
    */
    private hash<auto> prepareRecursiveQueryIntern(hash<auto> recursive, *hash<auto> opt) {
        if (*hash<auto> unknown = recursive - keys RecursiveQueryKeys) {
            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the \"recursive\" select option has unknown key(s) %s; "
                "known keys: %y", getDesc(), DataProvider::AbstractDataProvider::getErrorNames(keys unknown),
                keys RecursiveQueryKeys);
        }
        if (*string why = getRecursiveQueryUnsupportedReasonImpl()) {
            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: %s", getDesc(), why);
        }

        # the name of the CTE and its columns
        auto name = recursive.name ?? RecursiveQueryDefaultName;
        checkRecursiveQueryName(name, "the name of the common table expression");
        if (recursive.columns.typeCode() != NT_LIST || !recursive.columns) {
            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the \"columns\" key of the \"recursive\" select option must "
                "give the list of the columns of the common table expression; got %s instead", getDesc(),
                DataProvider::AbstractDataProvider::getErrorValue(recursive.columns));
        }
        list<string> cols = ();
        hash<string, bool> col_map;
        foreach auto col in (recursive.columns) {
            checkRecursiveQueryName(col, "a column of the common table expression");
            if (col_map{col.lwr()}) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the column %y of the common table expression is given "
                    "more than once", getDesc(), col);
            }
            col_map{col.lwr()} = True;
            cols += col;
        }

        # the depth column and limit
        *string depth;
        if (exists recursive.depth) {
            checkRecursiveQueryName(recursive.depth, "the depth column");
            depth = recursive.depth;
            if (col_map{depth.lwr()}) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the depth column %y is also a column of the common table "
                    "expression", getDesc(), depth);
            }
        }
        *int max_depth;
        if (exists recursive.max_depth) {
            if (recursive.max_depth.typeCode() != NT_INT || recursive.max_depth < 0) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the \"max_depth\" key of the \"recursive\" select option "
                    "must be an integer that is not negative; got %s instead", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorValue(recursive.max_depth));
            }
            if (!depth) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the \"max_depth\" key of the \"recursive\" select option "
                    "needs the \"depth\" key, which gives the depth column", getDesc());
            }
            max_depth = recursive.max_depth;
            *int limit = getRecursiveQueryMaxDepthLimitImpl();
            if (exists limit && max_depth > limit) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the %s driver runs recursive queries to a depth of at "
                    "most %d; \"max_depth\" is %d", getDesc(), ds.getDriverName(), limit, max_depth);
            }
        }

        # UNION ALL or UNION
        bool union_all;
        switch (recursive."union") {
            case NOTHING:
            case "all":
                union_all = True;
                break;
            case "distinct":
                if (!recursiveQuerySupportsUnionDistinctImpl()) {
                    throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the %s driver needs UNION ALL in a recursive query; "
                        "use \"union\": \"all\" with \"depth\" and \"max_depth\"", getDesc(), ds.getDriverName());
                }
                union_all = False;
                break;
            default:
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the \"union\" key of the \"recursive\" select option "
                    "must be \"all\" or \"distinct\"; got %s instead", getDesc(),
                    DataProvider::AbstractDataProvider::getErrorValue(recursive."union"));
        }

        # the anchor and the step
        AbstractTable anchor_table;
        hash<auto> anchor = getRecursiveQueryMemberIntern("anchor", recursive.anchor, cols.size(), opt,
            \anchor_table);
        AbstractTable step_table;
        hash<auto> step = getRecursiveQueryMemberIntern("step", recursive.step, cols.size(), opt, \step_table);

        # the descriptions of the columns of the CTE from the anchor's columns
        hash<string, hash<auto>> desc_columns;
        hash<string, bool> typed;
        foreach string col in (cols) {
            *hash<auto> cdesc = getRecursiveQueryColumnDescIntern(anchor_table, anchor, anchor.columns[$#], opt);
            if (cdesc) {
                typed{col} = True;
            } else {
                # an expression of an unknown type; the description is only used to name the column
                cdesc = {"qore_type": Type::String, "size": 4000};
            }
            desc_columns{col} = cdesc;
        }
        if (depth) {
            desc_columns{depth} = {"qore_type": Type::Int, "notnull": True};
            cols += depth;
        }
        # the template of the CTE is created by this table on its connection, not by the calling code with a
        # datasource that it gave (qore#8947): it is created without the internal option "caller_datasource"
        Tables cte_cache();
        AbstractTable cte = AbstractTable::getTable(ds, name, {"template": cte_cache});
        # the description is the library's: its native types are the type names of casts, which
        # sql_check_cast_type() checked (qore#9135)
        cte.setupLibraryTableIntern({"columns": desc_columns}, {"table_cache": cte_cache});
        cte.setRecursiveCte();

        # the step references the CTE by a join
        *string cte_alias;
        foreach hash<auto> i in (step.join.pairIterator()) {
            if (i.value.typeCode() != NT_HASH || !i.value.opt.recursive_cte) {
                continue;
            }
            if (cte_alias) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the step of the recursive query joins the common table "
                    "expression more than once", getDesc());
            }
            cte_alias = i.value.alias;
            step.join{i.key}.table = cte;
            remove step.join{i.key}.opt;
        }
        if (!cte_alias) {
            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the step of the recursive query does not join the common "
                "table expression; use join_inner_recursive() or join_left_recursive() in its \"join\" option",
                getDesc());
        }

        if (depth) {
            # the anchor's rows have depth 0, and each step adds 1
            anchor.columns = appendRecursiveQueryColumn(anchor.columns, cop_value(0));
            step.columns = appendRecursiveQueryColumn(step.columns, cop_plus(cte_alias + "." + depth, cop_value(1)));
            if (exists max_depth) {
                hash<auto> cond = {cte_alias + "." + depth: op_lt(max_depth)};
                switch (step."where".typeCode()) {
                    case NT_NOTHING:
                        step."where" = cond;
                        break;
                    case NT_LIST:
                        # a list of conditions is an "or" of them: the limit is added to each
                        step."where" = map {RecursiveDepthWherePrefix + cte_alias + "." + depth: op_lt(max_depth)}
                            + $1, step."where";
                        break;
                    default:
                        if (step."where" instanceof hash<DataProviderExpression>) {
                            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the where clause of the step of a recursive "
                                "query with \"max_depth\" must be a where hash or a list of where hashes; got a "
                                "DPQL expression", getDesc());
                        }
                        step."where" = {RecursiveDepthWherePrefix + cte_alias + "." + depth: op_lt(max_depth)}
                            + step."where";
                        break;
                }
            }
        }

        return {
            "cte": cte,
            "name": name,
            "columns": cols,
            "typed": typed,
            "anchor_table": anchor_table,
            "anchor": anchor,
            "step_table": step_table,
            "step": step,
            "union_all": union_all,
            "depth": depth,
            "max_depth": max_depth,
        };
    }

    #! Returns the given columns of a select with another column, in a list that can hold any column
    private static list<auto> appendRecursiveQueryColumn(list<auto> cols, auto col) {
        list<auto> rv = ();
        foreach auto c in (cols) {
            push rv, c;
        }
        push rv, col;
        return rv;
    }

    #! Checks the name of the common table expression of a recursive query or of one of its columns
    private checkRecursiveQueryName(auto name, string what) {
        if (name.typeCode() != NT_STRING) {
            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: %s must be a string; got type %y instead", getDesc(), what,
                name.type());
        }
        AbstractSqlUtilBase::checkIdentifier(name, ds.getDriverName());
        # a name with a dot is read as an alias and a column in a column reference
        if (name =~ /\./ || name =~ /^[0-9]+:/) {
            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: %s %y cannot have a \".\" or start with digits and a \":\"",
                getDesc(), what, name);
        }
    }

    #! Returns the select option hash of the anchor or the step of a recursive query, with its table
    private hash<auto> getRecursiveQueryMemberIntern(string key, auto member, int count, *hash<auto> opt,
            reference<AbstractTable> t) {
        if (member.typeCode() != NT_HASH) {
            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the %y key of the \"recursive\" select option expects a "
                "select option hash or a hash with \"table\" and \"select\" keys; got type %y instead", getDesc(),
                key, member.type());
        }
        t = self;
        *hash<auto> sh;
        if (member.hasKey("table") || member.hasKey("select")) {
            if (*hash<auto> other = member - ("table", "select")) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the %y key of the \"recursive\" select option has a hash "
                    "with unknown keys %s; expecting \"table\" and \"select\"", getDesc(), key,
                    DataProvider::AbstractDataProvider::getErrorNames(keys other));
            }
            if (exists member.table) {
                t = getSetOperandTableIntern(key, member.table, opt);
                validateSetOperationDatasource(t, "recursive query " + key);
            }
            if (member.select.typeCode() != NT_HASH) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the \"select\" key of the %y of the recursive query "
                    "expects a select option hash; got type %y instead", getDesc(), key, member.select.type());
            }
            sh = member.select;
        } else {
            sh = member;
        }
        t.validateOptionsIntern("OPTION-ERROR", t.getSelectOptions(), \sh);
        foreach string opt_key in (RecursiveQueryMemberRefusedOptions) {
            if (exists sh{opt_key}) {
                throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the %y of a recursive query cannot have the %y select "
                    "option", getDesc(), key, opt_key);
            }
        }
        if (sh.columns.typeCode() != NT_LIST || sh.columns.size() != count) {
            throw "RECURSIVE-QUERY-ERROR", sprintf("%s: the %y of the recursive query must give a list of %d "
                "column(s) in its \"columns\" option, one for each column of the common table expression; got %s "
                "instead", getDesc(), key, count, DataProvider::AbstractDataProvider::getErrorValue(sh.columns));
        }
        return sh;
    }

    #! Returns the description of the column of a recursive query that the given column of its anchor gives, or @ref nothing if its type is not known
    private *hash<auto> getRecursiveQueryColumnDescIntern(AbstractTable t, hash<auto> anchor, auto col,
            *hash<auto> opt) {
        switch (col.typeCode()) {
            case NT_STRING: {
                # a column of the anchor's table or of a table that it joins
                col =~ s/^[0-9]+://;
                AbstractTable ct = t;
                *string prefix = (col =~ x/^(\w+)\..+/)[0];
                if (prefix) {
                    splice col, 0, prefix.length() + 1;
                    if (prefix != anchor.alias) {
                        *AbstractTable jt = getRecursiveQueryJoinTableIntern(anchor, prefix, opt);
                        if (!jt) {
                            return;
                        }
                        ct = jt;
                    }
                }
                *AbstractColumn c = ct.describeIntern(){col};
                if (!c) {
                    return;
                }
                hash<auto> desc = c.getDescriptionHash();
                # the description gives the type of the column only
                return desc{"qore_type", "native_type", "size", "scale"};
            }
            case NT_HASH: {
                switch (col.cop) {
                    case COP_AS:
                        return getRecursiveQueryColumnDescIntern(t, anchor, col.column, opt);
                    case COP_CAST: {
                        string type = col.arg[0];
                        hash<auto> desc;
                        if (RecursiveQueryCastTypes{type.lwr()}) {
                            desc.qore_type = RecursiveQueryCastTypes{type.lwr()};
                        } else {
                            desc.native_type = type;
                        }
                        if (exists col.arg[1] && col.arg[1] != "*") {
                            desc.size = col.arg[1];
                        }
                        if (exists col.arg[2]) {
                            desc.scale = col.arg[2];
                        }
                        if (desc.qore_type == Type::String && !exists desc.size) {
                            desc.size = 4000;
                        }
                        return desc;
                    }
                    case COP_VALUE: {
                        switch (col.arg.typeCode()) {
                            case NT_INT: return {"qore_type": Type::Int};
                            case NT_FLOAT: return {"qore_type": Type::Float};
                            case NT_NUMBER: return {"qore_type": Type::Number};
                            case NT_DATE: return {"qore_type": Type::Date};
                            case NT_STRING: return {"qore_type": Type::String, "size": max(col.arg.length(), 1)};
                        }
                        return;
                    }
                }
                return;
            }
        }
    }

    #! Returns the table that the anchor of a recursive query joins with the given alias or name, if any
    private *AbstractTable getRecursiveQueryJoinTableIntern(hash<auto> anchor, string alias, *hash<auto> opt) {
        foreach auto js in (anchor.join.iterator()) {
            if (js.typeCode() != NT_HASH) {
                continue;
            }
            auto table = js.table;
            *string jname = js.alias;
            if (!jname) {
                if (table.typeCode() == NT_STRING) {
                    jname = table;
                } else if (table instanceof AbstractTable || table instanceof Table) {
                    jname = table.getName();
                }
            }
            if (jname != alias) {
                continue;
            }
            if (table.typeCode() == NT_STRING) {
                return getSubtableFromString(table, opt);
            }
            # the policy of the caller for a table object (qore#8947)
            if (table instanceof AbstractTable) {
                return getSubtableFromObject(table);
            }
            if (table instanceof Table) {
                return getSubtableFromObject(cast<Table>(table).getTable());
            }
        }
    }

    #! Returns the SQL keyword of a set operator
    /** The default implementation returns the standard SQL keyword; a driver whose database has another keyword or
        does not support the operator overrides it

        @param op the set operator: \c "union", \c "union_all", \c "intersect" or \c "except"

        @return the SQL of the operator

        @throw SET-OPERATOR-ERROR the database does not support the set operator

        @since %SqlUtil 3.11.0
    */
    private string getSetOperatorSql(string op) {
        return SetOperatorSql{op};
    }

    #! Returns the given table from the argument, resolving a table name to a table object
    /** Resolution order:
        - the \c "tablecode" callback option, if present (see
          @ref SqlUtil::AbstractTable::SqlDataCallbackOptions "SqlDataCallbackOptions"; note that plain select
          calls take no such option)
        - the resolver registered with
          @ref SqlUtil::sqlutil_register_table_resolver() "sqlutil_register_table_resolver()", if any
        - otherwise a new table object is created for the name

        A resolved table reads its entire description from the database the first time SQL is generated for it,
        so an application that already holds resolved table objects should register a resolver returning them;
        otherwise every SQL-generation call for a query with a name-referenced join or sub-select re-reads the
        description of every referenced table.  Register
        @ref SqlUtil::sqlutil_get_cached_table() "sqlutil_get_cached_table()" to use the cache provided by this module instead.

        Code that is restricted from database access (@ref Qore::PO_NO_DATABASE "PO_NO_DATABASE"), also without a
        sandbox, gets no table from the name of a table of a connection that it does not own (see
        @ref sqlutil_sandbox_table_names).  Other code that has no access of its own to the application's data (code
        that is restricted or acts for restricted code, see @ref Qore::SandboxManager::isRestricted()
        "SandboxManager::isRestricted()", and code of a tenant) resolves any name on the connection of a table that it
        holds, whether it created the table or the host lent it to it, as it gets the connection itself (see
        @ref sqlutil_sandbox_connection_owner), but never with the resolver that the application registered, which
        such code does not get either (see @ref SqlUtil::sqlutil_get_table_resolver() "sqlutil_get_table_resolver()");
        a trusted (governed) sandbox and other parse options, such as those of thread or process control, do not
        limit which tables a name reaches.  For code restricted from database access:
        - this table's own name gives this table: a name that the database resolves to this table as the table's own
          driver resolves names, without a query of another table (see isOwnTableName())
        - on the connection of a table that it owns (one that it created; see
          @ref SqlUtil::sqlutil_caller_owns_object_connection() "sqlutil_caller_owns_object_connection()"), a name is
          resolved with the \c "tablecode" option, if present, or with a new table object
        - any other name raises \c TABLE-ACCESS-DENIED; a table object can be given instead wherever a table name can
          be given (join tables, \c in_select sub-selects, set operations and the members of recursive queries),
          under the rules of getSubtableFromObject()

        @param table the table name to resolve
        @param opt optional call options; the \c "tablecode" option is used to resolve the name if present

        @return the table for the given name

        @throw TABLE-ACCESS-DENIED the caller is code that is restricted from database access, the name is not this
        table's own name, and the caller does not own this table

        @note No table object is retained by this object; whoever resolves the name owns the object's lifecycle,
        so a table whose definition changes is discarded by the same code that cached it

        @see
        - @ref SqlUtil::sqlutil_register_table_resolver() "sqlutil_register_table_resolver()"
        - @ref SqlUtil::sqlutil_get_cached_table() "sqlutil_get_cached_table()"
    */
    AbstractTable getSubtableFromString(string table, *hash<auto> opt) {
        # the policy of sqlutil_get_table_resolver(): code without access of its own to the application's data gets
        # no table of a connection that it does not own from a name (qore#8947)
        if (sqlutil_caller_lacks_host_data_access()) {
            if (isOwnTableName(table)) {
                return self;
            }
            # code that may not access a database has no connection of its own: it resolves names only on the
            # connection of a table that it owns; other such code (restricted code, a tenant) holds the connection
            if (!callerOwnsConnection()) {
                throw "TABLE-ACCESS-DENIED", sprintf("%s: the calling code is restricted or may not access a "
                    "database, so it cannot resolve the table name %y on this connection; give a table object that "
                    "it was given on this connection instead (see AbstractTable::getSubtableFromObject())",
                    getDesc(), table);
            }
            # its own connection: the name is resolved as the code could resolve it itself, not by the application's
            # resolver
            return opt.tablecode ? opt.tablecode(ds, table) : (new Table(ds, table)).getTable();
        }
        # the "tablecode" callback is the caller's code, which gets this table's connection, as getDatasource() gives
        # it to the caller
        if (opt.tablecode) {
            return opt.tablecode(ds, table);
        }
        # without a resolver of the application, the table is created by this module on this table's connection for
        # the calling code: it belongs to this table's owner, so code restricted from database access gets the
        # connection from it only as from this table
        if (!sqlutil_has_table_resolver()) {
            return (new Table(ds, table, {"datasource_of": self})).getTable();
        }
        # code that lacks access of its own to the application's data resolves names above
        return sqlutil_resolve_table(ds, table);
    }

    #! Returns the given table object if the calling code may use it in a query of this table
    /** A table object that is used in a query of this table (a join table, an \c in_select sub-select, the table of a
        set operation or of a member of a recursive query, the source of an insert-select or a create-as-select, the
        table that a partition exchange moves the data of a partition into) has its name, and for a class of the
        caller any SQL, written in SQL that runs on this table's connection.
        Code that has no access of its own to the application's data (the code that getSubtableFromString() resolves
        no other name for; see @ref sqlutil_sandbox_table_names) may therefore use only:
        - this table
        - a table object that it was given, of this table's connection: an object that was not created for such code
          (neither by its sandbox nor by other code, such as this module, while such code was served; also as a copy
          or by deserialization), of a class that restricted code did not declare
          (@ref Qore::SandboxManager::isFromRestrictedProgram() "SandboxManager::isFromRestrictedProgram()"); an
          object that was created for such code is never one that such code was given, also when the host gives it
          to other such code later, so a host creates the table objects that it gives beforehand
        - for restricted code that is not restricted from database access, any table object of this table's
          connection, which it holds with this table, whether it created this table or the host lent it to it (see
          @ref sqlutil_sandbox_connection_owner): an object that its sandbox created (see
          @ref Qore::SandboxManager::isObjectOwnedByCaller() "SandboxManager::isObjectOwnedByCaller()"), or one of a
          class that restricted code did not declare

        Any other object raises \c TABLE-ACCESS-DENIED; other code may use any table object.  The connection of the
        object is compared with this table's by identity, so an object that answers with another connection is not
        used.  Code restricted from database access (@ref Qore::PO_NO_DATABASE "PO_NO_DATABASE") without a sandbox
        has no sandbox to record the objects that it creates: it cannot create a connection, and it uses only the
        objects of this table's connection that were not created for it.

        @param table the table object to use in a query of this table

        @return \a table

        @throw TABLE-ACCESS-DENIED the calling code has no access of its own to the application's data and may not
        use the table object in a query of this table

        @since %SqlUtil 3.11.0
    */
    AbstractTable getSubtableFromObject(AbstractTable table) {
        if (table == self || !sqlutil_caller_lacks_host_data_access()) {
            return table;
        }
        # the answer of a class of the caller is used only if it is this table's connection, where the query runs
        if (table.usesDatasource(ds)) {
            bool db_denied = SandboxManager::isCallerRestricted(DOM_DATABASE);
            bool restricted_class = SandboxManager::isFromRestrictedProgram(table);
            # an object of a connection that it holds, where it may run any SQL itself: one that it created, or one of a
            # class that restricted code did not declare
            if (callerOwnsConnection() && (!restricted_class || SandboxManager::isObjectOwnedByCaller(table))) {
                return table;
            }
            # an object that it was given: one that was not created for such code, of a class that restricted code did
            # not declare; code restricted from database access without a sandbox owns every object for the owner
            # checks
            if (!restricted_class && !table.created_for_confined
                    && (!SandboxManager::isObjectOwnedByCaller(table)
                        || (db_denied && !SandboxManager::isSandboxed()))) {
                return table;
            }
        }
        throw "TABLE-ACCESS-DENIED", sprintf("%s: the calling code is restricted or may not access a database, so it "
            "cannot use a table object in a query of this table unless the object was given to it on this table's "
            "connection, or the object is of this table's connection and its sandbox created that connection (see "
            "AbstractTable::getSubtableFromObject())", getDesc());
    }

    #! Returns @ref True if the given name is this table's own name
    /** A name is the table's own name if the database resolves it to this table as the driver of the table resolves
        a name for a new table object, also with the schema of the table where the driver supports one, without a
        query of another table; code without access of its own to the application's data gets this table from it in
        getSubtableFromString(), and the host code gets the same table from it.

        The default implementation compares the name without a schema, ignoring case, as the identifiers of most
        databases are not case-sensitive unless they are quoted, and a name with a schema with the name of the schema
        that getOwnTableSchemaName() returns; a driver whose names resolve otherwise overrides isOwnTableNameImpl().

        @param table the table name

        @return @ref True if \a table is this table's own name

        @since %SqlUtil 3.11.0
    */
    bool isOwnTableName(string table) {
        return isOwnTableNameImpl(table);
    }

    #! Returns @ref True if the given name is this table's own name; see isOwnTableName()
    /** @param table the table name

        @return @ref True if \a table is this table's own name

        @since %SqlUtil 3.11.0
    */
    private bool isOwnTableNameImpl(string table) {
        string own = getName().lwr();
        if (table.lwr() == own) {
            return True;
        }
        # a name with the schema of the table, given as an ordinary identifier
        *list<*string> l = (table =~ x/^(\w+)\.(.+)$/);
        if (!l || l[1].lwr() != own) {
            return False;
        }
        *string schema = getOwnTableSchemaName();
        return exists schema && l[0].lwr() == schema.lwr();
    }

    #! Returns the name of the schema of the table that a name of the table can be given with, if any
    /** The default implementation returns @ref nothing "nothing": a name with a schema is then not the table's own name (see
        isOwnTableName())

        @return the name of the schema of the table, or @ref nothing if the driver does not support a schema in a
        table name

        @since %SqlUtil 3.11.0
    */
    private *string getOwnTableSchemaName() {
    }

    #! Returns @ref True if a foreign constraint of a table on this connection that names its target so references this table
    /** A name with a schema is this table's name only with its schema, and a name without one only if the table is in
        the schema in which the connection finds such a name: a table \c "s.t" is not the target \c "t" of a foreign
        constraint, unless \c "s" is the default schema (qore#9725).  This needs a driver that knows the default schema
        (PostgreSQL and Oracle); with any other driver a name without a schema is this table's name whatever its schema,
        as MySQL gives the targets of foreign constraints without their schemas, and SQL Server those in the schema of
        the constraint's table.

        @param table the name of the target table of a foreign constraint
        @param cache a table cache of the connection from which a value of the connection is taken that is needed for
        the check, so that it is read once for all the tables of the cache
        @param ignore_case @ref True to accept a name that differs only in case from this table's; ignored by a driver
        that always compares the names as the database does (PostgreSQL)

        @return @ref True if \a table is this table

        @since %SqlUtil 3.23.0
    */
    bool isForeignConstraintTarget(string table, *Tables cache, bool ignore_case = False) {
        return isForeignConstraintTargetImpl(table, cache, ignore_case);
    }

    #! Returns @ref True if the given name of the target of a foreign constraint is this table; see isForeignConstraintTarget()
    /** The default implementation compares the names, with the schemas that getOwnTableSchemaName() and
        getDefaultTableSchemaName() return, whose case is ignored

        @param table the name of the target table of a foreign constraint
        @param cache a table cache of the connection from which values of the connection can be taken
        @param ignore_case @ref True to accept a name that differs only in case from this table's

        @return @ref True if \a table is this table

        @since %SqlUtil 3.23.0
    */
    private bool isForeignConstraintTargetImpl(string table, *Tables cache, bool ignore_case) {
        string own = ignore_case ? name.lwr() : name;
        *string schema = getOwnTableSchemaName();
        if ((ignore_case ? table.lwr() : table) == own) {
            *string default_schema = exists schema ? getDefaultTableSchemaName() : NOTHING;
            return !exists default_schema || default_schema.lwr() == schema.lwr();
        }
        if (!exists schema) {
            return False;
        }
        *list<*string> l = (table =~ x/^(\w+)\.(.+)$/);
        return l && (ignore_case ? l[1].lwr() : l[1]) == own && l[0].lwr() == schema.lwr();
    }

    #! Returns the name of the schema in which the connection finds a table whose name is given without a schema, if any
    /** The default implementation returns @ref nothing "nothing": a name without a schema is then this table's name whatever its
        schema (see isForeignConstraintTarget())

        @return the name of the default schema of the connection, or @ref nothing if it is not known

        @since %SqlUtil 3.23.0
    */
    private *string getDefaultTableSchemaName() {
    }

    private ensureColumnsForDpql() {
        if (!columns) {
            l.lock();
            on_exit l.unlock();
            getColumnsUnlocked();
        }
    }

    private hash<string, hash<DataProviderExpressionInfo>> getDpqlExpressionInfoMap() {
        return cast<hash<string, hash<DataProviderExpressionInfo>>>(
            map {$1.key: $1.value.exp}, getExpressionMap().pairIterator());
    }

    private hash<QueryInfo> getDpqlExpressionQueryInfo() {
        return <QueryInfo>{
            "table": self,
            "args": (),
            "query_hash": {},
            "pseudo_column_map": {} + getPseudoColumnHash(),
            "expression_map": getExpressionMap(),

            # backwards-compatibility
            "where_operator_map": getWhereOperatorMap(),
            "column_operator_map": getColumnOperatorMap(),
        };
    }

    private hash<DataProviderExpression> parseDpqlExpressionIntern(string dpql, int role,
            AbstractDataProviderType expected_type) {
        hash<DataProviderExpression> exp = DataProvider::parseDpqlExpression(dpql, getDpqlExpressionInfoMap());
        ensureColumnsForDpql();
        hash<QueryInfo> qinfo = getDpqlExpressionQueryInfo();
        getExpressionIntern(\qinfo, role, exp, expected_type);
        return exp;
    }

    # DPQL uses Qore substring offsets. The SQL dialects all take a one-based start, but disagree on
    # negative starts. Build expressions so each occurrence of a bound argument gets its own placeholder
    # in SQL order, using the driver's character length and conditional operators.
    private:internal static string renderSqlExpression(code render, reference<hash<QueryInfo>> info, int role,
            hash<DataProviderExpression> exp) {
        if (exp.exp != DP_FUNC_SUBSTR) {
            return render(\info, role, exp.args);
        }
        # The parser represents a literal null by NOTHING. Only arguments actually written are
        # present in the list. Fold a missing argument before any dialect can omit the length.
        foreach auto arg in (exp.args) {
            if (!exists arg || arg.typeCode() == NT_NULL) {
                return "NULL";
            }
        }
        list<auto> args = sqlSubstringArgs(exp);
        # A CASE expression repeats its operands. Count the bound leaves before the recursive SQL
        # renderers build those branches, including drivers that bind literals themselves (Firebird).
        list<auto!> pending = args;
        int binds = 0;
        while (pending) {
            auto arg = pop pending;
            if (arg instanceof hash<DataProviderExpression>) {
                pending += arg.exp == DP_FUNC_SUBSTR ? sqlSubstringArgs(arg) : arg.args;
            } else if (!(arg instanceof hash<DataProviderFieldReference>) && ++binds > 1000) {
                throw "SUBSTR-BIND-LIMIT", "SQL for substr() exceeds the limit of 1000 bind arguments";
            }
        }
        return render(\info, role, args);
    }

    private:internal static list<auto> sqlSubstringArgs(hash<DataProviderExpression> exp) {
        auto text = exp.args[0];
        auto start = exp.args[1];
        bool has_count = exp.args.size() == 3;
        auto count = exp.args[2];
        bool fixed = start.typeCode() == NT_INT;
        if (fixed && start >= 0 && (!has_count || (count.typeCode() == NT_INT && count >= 0))) {
            return has_count ? (text, start + 1, count) : (text, start + 1);
        }
        auto size = <DataProviderExpression>{"exp": DP_OP_LENGTH, "args": (text,)};
        auto offset;
        offset = start;
        if (!fixed || start < 0) {
            auto from_end = <DataProviderExpression>{"exp": DP_OP_PLUS, "args": (size, start)};
            # Before the first character Qore returns the empty string, as at the end.
            auto negative = <DataProviderExpression>{"exp": DP_OP_TERNARY, "args": (
                <DataProviderExpression>{"exp": DP_SEARCH_OP_LT, "args": (from_end, 0)}, size, from_end)};
            offset = fixed ? negative : <DataProviderExpression>{"exp": DP_OP_TERNARY, "args": (
                <DataProviderExpression>{"exp": DP_SEARCH_OP_LT, "args": (start, 0)}, negative, start)};
        }
        auto position = <DataProviderExpression>{"exp": DP_OP_PLUS, "args": (offset, 1)};
        if (has_count && (count.typeCode() != NT_INT || count < 0)) {
            # A negative length leaves that many characters off the end.
            auto remaining = <DataProviderExpression>{"exp": DP_OP_MINUS, "args": (size, offset)};
            auto n = <DataProviderExpression>{"exp": DP_OP_PLUS, "args": (remaining, count)};
            auto clipped = <DataProviderExpression>{"exp": DP_OP_TERNARY, "args": (
                <DataProviderExpression>{"exp": DP_SEARCH_OP_LT, "args": (n, 0)}, 0, n)};
            auto length = count.typeCode() == NT_INT ? clipped : <DataProviderExpression>{"exp": DP_OP_TERNARY,
                "args": (<DataProviderExpression>{"exp": DP_SEARCH_OP_LT, "args": (count, 0)}, clipped, count)};
            return (text, position, length);
        }
        return has_count ? (text, position, count) : (text, position);
    }

    #! Returns whether a comparison result can be an operand of another comparison
    /** @return @ref True by default. Drivers whose SQL dialect forbids such operands override this method
        to return @ref False so the renderer rejects the expression before binding either operand.

        @since %SqlUtil 3.46
    */
    private bool supportsNestedComparisonsImpl() {
        return True;
    }

    private:internal static bool isComparisonArg(auto arg) {
        if (!(arg instanceof hash<DataProviderExpression>) || !arg.exp
                || AbstractDataProvider::isEncodingInvalid(arg.exp)) {
            return False;
        }
        return exists ComparisonSql{OperatorAliasMap{arg.exp} ?? arg.exp};
    }

    #! Renders a binary comparison, checking both operands before binding either one
    /** @throw EXPRESSION-ERROR the database cannot compare a comparison result
        @since %SqlUtil 3.46
    */
    string getComparisonExpression(reference<hash<QueryInfo>> info, int role, string op, list<auto> args) {
        bool left = isComparisonArg(args[0]);
        bool right = isComparisonArg(args[1]);
        if ((left || right) && !supportsNestedComparisonsImpl()) {
            throw "EXPRESSION-ERROR", sprintf("%s does not support a nested comparison as a comparison operand",
                self.className());
        }
        if (op == OP_EQ || op == OP_NE) {
            bool null0 = (args[0] === NULL || !exists args[0]);
            bool null1 = (args[1] === NULL || !exists args[1]);
            if (null0 && null1) {
                return op == OP_EQ ? "1 = 1" : "1 = 0";
            }
            if (null0 || null1) {
                string value = getExpressionArg(\info, role, args[null0 ? 1 : 0], AbstractDataProviderTypeMap."any");
                return (left || right ? "(" + value + ")" : value) + (op == OP_EQ ? " is null" : " is not null");
            }
        }
        string a = getExpressionArg(\info, role, args[0], AbstractDataProviderTypeMap."any");
        string b = getExpressionArg(\info, role, args[1], AbstractDataProviderTypeMap."any");
        return sprintf("%s %s %s", left ? "(" + a + ")" : a, ComparisonSql{op}, right ? "(" + b + ")" : b);
    }

    string getExpressionArg(reference<hash<QueryInfo>> info, int role, auto arg,
            AbstractDataProviderType expected_type) {
        if (arg instanceof hash<DataProviderFieldReference>) {
            # FIXME: check type
            return getColumnNameIntern(\info, arg.field);
        }
        if (arg instanceof hash<DataProviderExpression>) {
            if (!arg.exp) {
                throw "EXPRESSION-ERROR", sprintf("expression %s is invalid; missing the \"exp\" key",
                    DataProvider::AbstractDataProvider::getErrorValue(arg));
            }
            # an expression that is not valid in its encoding is not known: a UTF-16 one raised
            # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
            *hash<auto> exp = DataProvider::AbstractDataProvider::isEncodingInvalid(arg.exp)
                ? NOTHING
                : info.expression_map{arg.exp} ?? info.expression_map{OperatorAliasMap{arg.exp}};
            if (!exp) {
                throw "EXPRESSION-ERROR", sprintf("expression %s does not have an implementation in module %y; known "
                    "expressions: %y", DataProvider::AbstractDataProvider::getErrorName(arg.exp), self.className(),
                    keys info.expression_map);
            }
            on_error rethrow $1.err, sprintf("%s (while processing expression %y)", $1.desc, arg.exp);
            AbstractDataProvider::verifyExpression(role, exp.exp, LC_All, expected_type,
                cast<hash<DataProviderExpression>>(arg));
            # an expression without SQL on this database, as in a column or an argument of another expression, is
            # refused as in a where clause; before, calling its missing code raised PSEUDO-METHOD-DOES-NOT-EXIST
            if (!exists exp.code) {
                AbstractTable::throwNotPushdownable(arg.exp);
            }
            string exp_name = info.expression_map{arg.exp} ? arg.exp : OperatorAliasMap{arg.exp};
            string res;
            if (map True, arg.args, $1 instanceof list<auto>) {
                res = getListExpressionIntern(exp.code, \info, role, getBindExpressionImpl(info, arg));
            } else {
                res = renderSqlExpression(exp.code, \info, role, getBindExpressionImpl(info, arg));
            }
            if (UnwrappedArithmeticExps{exp_name}) {
                info.last_expr_kind = SQL_EXPR_ARITH;
            } else if (ConcatCops{exp_name}) {
                info.last_expr_kind = SQL_EXPR_CONCAT;
            } else if (exp_name != COP_DISTINCT && exp_name != COP_AS) {
                info.last_expr_kind = SQL_EXPR_SIMPLE;
            }
            return res;
        }

        push info.args, arg instanceof list<auto>
            ? sqlutil_list_argument(info, NOTHING, arg, role == ER_Search ? "WHERE-ERROR" : "EXPRESSION-ERROR")
            : arg;
        info.last_expr_kind = SQL_EXPR_SIMPLE;
        return "%v";
    }

    private string getFromIntern(string from, *hash<auto> qh) {
        return from;
    }

    private list<auto> getGroupByListUnlocked(reference<hash<QueryInfo>> info, list<auto> coll) {
        return getGroupOrderByListIntern(\info, "groupby", coll);
    }

    private list<auto> getOrderByListIntern(reference<hash<QueryInfo>> info, list<auto> coll) {
        return getGroupOrderByListIntern(\info, "orderby", coll);
    }

    #! returns True if the name is a column alias of a distinct column (ex: <tt>cop_as(cop_distinct("x"), "y")</tt>)
    private static bool isDistinctAliasIntern(hash<QueryInfo> info, string name) {
        auto def = info.pseudo_column_map{name};
        return def.typeCode() == NT_STRING && def =~ /^distinct\s+/i;
    }

    private list<auto> getGroupOrderByListIntern(reference<hash<QueryInfo>> info, string key, list<auto> coll) {
        list<auto> ce = ();

        code do_int = sub (int cv) {
            if (!coll) {
                if (cv > columns.size())
                    throw "SELECT-ERROR", sprintf("%s %d: %s does not support numeric column offsets for the %s "
                        "expression, and the table has %d column%s", key, cv, ds.getDriverName(), key, columns.size(),
                        columns.size() == 1 ? "" : "s");
                ce += getColumnSqlName(columns.keys()[cv - 1]);
            } else {
                if (cv > coll.size())
                    throw "SELECT-ERROR", sprintf("%s %d: %s does not support numeric column offsets for the %s "
                        "expression, and %d column%s %s given in the select argument", key, cv, ds.getDriverName(),
                        key, coll.size(), coll.size() == 1 ? "" : "s", coll.size() == 1 ? "was" : "were");
                # the SQL of the column's expression, without its alias (plus its bound args if any, qore#9798)
                if (info.select_column_args{cv - 1}) {
                    info.args += info.select_column_args{cv - 1};
                }
                ce += coll[cv - 1];
            }
        };

        foreach auto cv in (info.query_hash{key}) {
            switch (cv.typeCode()) {
                case NT_STRING: {
                    if (cv.toInt() == cv) {
                        do_int(cv.toInt());
                    } else if (key == "orderby" && isDistinctAliasIntern(info, cv)) {
                        # issue #6331: a select-list alias of a distinct column is ordered by its name, which every
                        # database accepts in "order by"; its definition is not an expression
                        ce += getAliasSqlName(cv);
                    } else {
                        ce += getColumnNameIntern(\info, cv);
                    }
                    break;
                }

                case NT_HASH: {
                    ce += doColumnOperatorIntern(\info, cv);
                    break;
                }

                case NT_INT: {
                    do_int(cv);
                    break;
                }

                default:
                    throw "SELECT-ERROR", sprintf("%s: don't know how to parse argument type %y (value: %y) in %s "
                        "list, expecting \"string\" or \"hash\"", getDesc(), cv.type(), cv, key);
            }
        }
        return ce;
    }

    private doForUpdate(reference<string> sql) {
        sql += " for update";
    }

    #! Appends the locking clause of a select with the \c "forupdate" option
    /** The default implementation calls doForUpdate(); a driver whose locking clause depends on the query overrides it

        @param info the query information
        @param sql the SQL of the select

        @since %SqlUtil 3.11.0
    */
    private doForUpdateQueryIntern(hash<QueryInfo> info, reference<string> sql) {
        doForUpdate(\sql);
    }

    private doForNonKeyUpdate(reference<string> sql) {
        throw "NONKEY-UPDATE-LOCK-NOT-SUPPORTED", "non-key update locks are not implemented by this driver";
    }

    private doForShare(reference<string> sql) {
        throw "FORSHARE-NOT-SUPPORTED",
            sprintf("%s: database driver %y does not support shared row locks (\"forshare\" select option)",
                getDesc(), ds.getDriverName());
    }

    #! Checks the @ref select_option_lock_wait "lock_wait" select option of a select
    /** @param qh the select option hash, which has the \c "lock_wait" option

        @return a hash with \c mode (\c "nowait", \c "skip_locked" or \c "wait") and, for \c "wait", \c seconds

        @throw SELECT-ERROR the select is not a locking select (it has neither \c "forupdate" nor \c "forshare", or
        it has a \c "superquery"), the value of the option is not valid, or the database does not support the mode

        @since %SqlUtil 3.11.0
    */
    private hash<auto> checkLockWaitIntern(hash<auto> qh) {
        auto v = qh.lock_wait;
        hash<auto> rv;
        switch (v.typeCode()) {
            case NT_STRING:
                if (v == "nowait" || v == "skip_locked") {
                    rv = {"mode": v};
                }
                break;
            case NT_INT:
                if (v >= 0) {
                    rv = {"mode": "wait", "seconds": v};
                }
                break;
        }
        if (!rv) {
            throw "SELECT-ERROR", sprintf("%s: invalid \"lock_wait\" select option %s; expecting \"nowait\", "
                "\"skip_locked\" or a number of seconds to wait for a lock (an integer greater than or equal to 0)",
                getDesc(), DataProvider::AbstractDataProvider::getErrorValue(v));
        }
        if ((!qh.forupdate && !qh.forshare) || qh.superquery) {
            throw "SELECT-ERROR", sprintf("%s: the \"lock_wait\" select option (%y) needs a locking select: the "
                "\"forupdate\" or \"forshare\" option without a \"superquery\"", getDesc(), v);
        }
        if (!supportsLockWait(rv.mode)) {
            throw "SELECT-ERROR", sprintf("%s: the database (driver %y) does not support the %y mode of the "
                "\"lock_wait\" select option", getDesc(), ds.getDriverName(), rv.mode);
        }
        return rv;
    }

    #! Appends the clause of the @ref select_option_lock_wait "lock_wait" select option to a locking select
    /** @param sql the SQL of the select, which ends with its locking clause
        @param mode \c "nowait", \c "skip_locked" or \c "wait"
        @param seconds the number of seconds to wait for a lock for the \c "wait" mode

        @since %SqlUtil 3.11.0
    */
    private doLockWait(reference<string> sql, string mode, *int seconds) {
        switch (mode) {
            case "nowait": sql += " nowait"; break;
            case "skip_locked": sql += " skip locked"; break;
            case "wait": sql += sprintf(" wait %d", seconds); break;
        }
    }

    private string getSelectSqlName(*hash<auto> qh) {
        if (!exists qh.partition) {
            return getSqlName();
        }
        if (!supportsPartitionRead()) {
            throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support named partition "
                "qualification in selects", getDesc(), ds.getDriverName());
        }

        l.lock();
        on_exit l.unlock();
        return getPartitionReadSqlNameImpl(qh.partition);
    }

    #! Returns the SQL of a column operator given as the join column of a column in a join
    /** The columns of the operator that are given without a table alias are columns of the joined table

        @param info the query information
        @param t the joined table
        @param an the alias of the joined table in SQL, or its name if it has no alias
        @param key the column of the other table that the operator's value is compared with
        @param cop the column operator description hash

        @return the SQL of the operator

        @throw SELECT-ERROR the operator gives a column alias, which a join condition cannot use

        @since %SqlUtil 3.11.0
    */
    private string getJoinColumnOperatorIntern(reference<hash<QueryInfo>> info, AbstractTable t, string an,
            string key, hash<auto> cop) {
        hash<QueryInfo> cinfo = info;
        cinfo.table = t;
        cinfo.column_prefix = an;
        string sql = t.doColumnOperatorIntern(\cinfo, cop);
        if (cinfo.pseudo_column_map != info.pseudo_column_map) {
            throw "SELECT-ERROR", sprintf("%s: cannot use column operator %y with a column alias in the join column "
                "for column %y", getDesc(), cop.cop, key);
        }
        info.args = cinfo.args;
        return sql;
    }

    private string getColumnExpressionIntern(reference<hash<QueryInfo>> info, auto cvc) {
        switch (cvc.typeCode()) {
            case NT_HASH:
                return doColumnOperatorIntern(\info, cvc);
            case NT_STRING:
                return getColumnNameIntern(\info, cvc);
        }
        throw "SELECT-ERROR", sprintf("%s: column operator hash %s has an invalid \"column\" key; expecting a string "
            "column specification or a column operator description hash", getDesc(),
            DataProvider::AbstractDataProvider::getErrorValue(cvc));
    }

    #! Replays bound arguments of a column expression when a column operator declares that its SQL template repeats
    #! its column operand more than once via \c column_uses (e.g. MSSQL COP_TRUNC_DATE) (qore#9798)
    private:internal static replayColumnOperatorArgsIntern(reference<hash<QueryInfo>> info, auto cop, auto arg,
            *list<auto> cve_args) {
        if (!cve_args || cop.typeCode() != NT_STRING || DataProvider::AbstractDataProvider::isEncodingInvalid(cop)) {
            return;
        }
        *code<int(auto)> cu = info.column_operator_map{cop}.column_uses;
        if (!cu) {
            return;
        }
        int uses = cu(arg);
        for (int k = 1; k < uses; ++k) {
            info.args += cve_args;
        }
    }

    #! Records bound arguments and expression kind for any alias added to info.pseudo_column_map by a
    #! column operator (e.g. cop_as()) (qore#9798)
    private:internal static recordPseudoColumnArgsIntern(reference<hash<QueryInfo>> info, int arg_start,
            *hash<auto> prev_pcm, int col_kind) {
        if (info.pseudo_column_map == prev_pcm) {
            return;
        }
        *list<auto> alias_args = info.args.size() > arg_start ? info.args[arg_start..] : NOTHING;
        foreach string k in (keys info.pseudo_column_map) {
            if (!prev_pcm.hasKey(k) || prev_pcm{k} != info.pseudo_column_map{k}) {
                if (alias_args) {
                    info.pseudo_column_args{k} = alias_args;
                } else {
                    remove info.pseudo_column_args{k};
                }
                if (col_kind != SQL_EXPR_SIMPLE) {
                    info.pseudo_column_kind{k} = col_kind;
                } else {
                    remove info.pseudo_column_kind{k};
                }
            }
        }
    }

    private string doColumnOperatorIntern(reference<hash<QueryInfo>> info, hash<auto> cvc) {
        int cve_arg_start = info.args.size();
        *hash<auto> prev_pcm = info.pseudo_column_map;
        info.last_expr_kind = SQL_EXPR_SIMPLE;
        *string cve = cvc.column ? getColumnExpressionIntern(\info, cvc.column) : NOTHING;
        int cve_kind = info.last_expr_kind;
        *list<auto> cve_args = info.args.size() > cve_arg_start ? info.args[cve_arg_start..] : NOTHING;
        string sql = doColumnOperatorIntern(\info, cvc.cop, cvc.arg, cve, cvc.column);
        replayColumnOperatorArgsIntern(\info, cvc.cop, cvc.arg, cve_args);
        recordPseudoColumnArgsIntern(\info, cve_arg_start, prev_pcm, cve_kind);
        return sql;
    }

    #! Returns the SQL of a column operator and gives the SQL of its expression without any alias that it gives
    /** @param info the query information
        @param cvc the column operator description hash
        @param expr the SQL of the expression without its alias: for an operator that gives an alias (such as
        @ref SqlUtil::cop_as() "cop_as()"), the SQL that it gives the alias to; for any other operator, the SQL
        returned

        @return the SQL of the column operator
    */
    private:internal string doColumnOperatorIntern(reference<hash<QueryInfo>> info, hash<auto> cvc,
            reference<string> expr) {
        int cve_arg_start = info.args.size();
        *hash<auto> prev_pcm = info.pseudo_column_map;
        info.last_expr_kind = SQL_EXPR_SIMPLE;
        *string cve = cvc.column ? getColumnExpressionIntern(\info, cvc.column) : NOTHING;
        int cve_kind = info.last_expr_kind;
        *list<auto> cve_args = info.args.size() > cve_arg_start ? info.args[cve_arg_start..] : NOTHING;
        string sql = doColumnOperatorIntern(\info, cvc.cop, cvc.arg, cve, cvc.column, \expr);
        replayColumnOperatorArgsIntern(\info, cvc.cop, cvc.arg, cve_args);
        recordPseudoColumnArgsIntern(\info, cve_arg_start, prev_pcm, cve_kind);
        return sql;
    }

    #! Returns the SQL of the expression of a select-list column given as an expression that gives it an alias
    /** @param info the query information after the SQL of the column was generated; the alias expression records
        the SQL of its expression under the alias
        @param cv the column of the select list

        @return the SQL of the expression without the alias, or @ref nothing if the column is not an alias
        expression
    */
    private:internal static *string getSelectExpressionWithoutAliasIntern(hash<QueryInfo> info, hash<auto> cv) {
        if (!(cv instanceof hash<DataProviderExpression>)) {
            return;
        }
        if ((info.expression_map{cv.exp} ? cv.exp : OperatorAliasMap{cv.exp}) != COP_AS) {
            return;
        }
        auto alias = cv.args[1];
        if (alias.typeCode() == NT_STRING && info.pseudo_column_map{alias}.typeCode() == NT_STRING) {
            return info.pseudo_column_map{alias};
        }
    }

    # "column" is the column designator of the operator as given, for an operator with "withcolumn"
    # "expr" is given the SQL of the operator's expression without any alias that it gives
    private string doColumnOperatorIntern(reference<hash<QueryInfo>> info, auto cop, auto arg, *string cve,
            auto column, *reference<string> expr) {
        if (cop.typeCode() != NT_STRING) {
            throw "SELECT-ERROR", sprintf("%s: invalid column operator code %s; use column operator functions to "
                "create valid column specifications with supported column operators", getDesc(),
                DataProvider::AbstractDataProvider::getErrorValue(cop));
        }

        # an operator that is not valid in its encoding is no operator: a UTF-16 one raised ENCODING-CONVERSION-ERROR
        # in the lookup (qore#9006)
        *hash<auto> cmd = DataProvider::AbstractDataProvider::isEncodingInvalid(cop)
            ? NOTHING
            : info.column_operator_map{cop};
        if (!cmd) {
            throw "SELECT-ERROR", sprintf("%s: unknown column operator %s: expecting one of: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(cop), keys info.column_operator_map);
        }

        if (cmd.arg) {
            string at = arg.type();
            switch (cmd.arg) {
                default: {
                    if (at != cmd.arg)
                        throw "SELECT-ERROR", sprintf("%s: invalid argument to column operator %y; got type %y, "
                            "expecting %y", getDesc(), cop, at, cmd.arg);
                }
            }
        }

        int cve_kind = info.last_expr_kind;
        if (cmd.sqlvalue) {
            arg = getSqlValue(arg);
        } else if (cmd.argcolumn) {
            if (!cmd.argoptional || arg) {
                # issue #2555: allow the use of literal with other column operators; the value is written as an SQL
                # literal of the database, as cop_value() gives it in the select list, never as its text (qore#6574);
                # it is not bound, as the SQL of a column expression is also copied (an alias in a where clause, a
                # group by or order by position) and rendered out of the order of its text (a superquery)
                if (arg.cop == COP_VALUE) {
                    arg = getSqlValue(arg.arg);
                } else {
                    if (arg.typeCode() != NT_STRING) {
                        throw "SELECT-ERROR", sprintf("%s: expecting a string column designation for column "
                            "operator %y; got type %y instead (value: %s)", getDesc(), cop, arg.type(),
                            DataProvider::AbstractDataProvider::getErrorValue(arg));
                    }
                    arg = getColumnNameIntern(\info, arg);
                    if (ArithmeticCops{cop} && info.last_expr_kind != SQL_EXPR_SIMPLE) {
                        arg = sprintf("(%s)", arg);
                    }
                }
            }
        } else if (cmd.columnargs) {
            if (arg.args.typeCode() != NT_LIST) {
                throw "SELECT-ERROR", sprintf("%s: expecting a list of column designators for column operator %y; got "
                    "type %y instead", getDesc(), cop, arg.args.type());
            }
            foreach auto narg in (\arg.args) {
                switch (narg.typeCode()) {
                    case NT_STRING: narg = getColumnNameIntern(\info, narg); break;
                    case NT_HASH: narg = doColumnOperatorIntern(\info, narg); break;
                    # HACK: for COP_OVER. We need to handle situation when arg can be NOTHING
                    #       but also we have to validate non-NOTHING args to real columns.
                    case NT_NOTHING: if (cmd.columnargs_ignore_nothings) continue;
                    default: throw "COLUMN-ERROR", sprintf("%s: expecting a string column designator or a column "
                        "operator hash; got %s in position %d/%d instead", getDesc(),
                        DataProvider::AbstractDataProvider::getErrorValue(narg), $#,
                        arg.args.lsize());
                }
            }
        }

        if (!exists cve && !cmd.nocolumn && !cmd.columnargs) {
            throw "SELECT-ERROR", sprintf("%s: column operator %y requires a column argument name but none was "
                "provided", getDesc(), cop);
        }

        if (exists cve && ((ArithmeticCops{cop} && cve_kind != SQL_EXPR_SIMPLE)
                || (ConcatCops{cop} && cve_kind == SQL_EXPR_ARITH))) {
            cve = sprintf("(%s)", cve);
        }

        if (cmd.withalias) {
            # an alias is quoted when required, in the case given, as it names the key of the result
            switch (arg.typeCode()) {
                case NT_STRING: arg = getAliasSqlName(arg); break;
                case NT_HASH: {
                    # issue #2847: the alias is optional (ex: cop_seq() without one in insertFromSelect())
                    if (exists arg.as) {
                        arg.as = getAliasSqlName(arg.as);
                    }
                    break;
                }
            }
            string sql = cmd.code(cve, arg, \info.pseudo_column_map);
            # the expression without the alias: an operator that takes the alias as its argument (cop_as()) gives
            # the alias to its column, and one that takes it in the "as" key of its argument (cop_seq()) gives its
            # SQL without it when it is called without it; both are generated SQL, never SQL cut from other SQL
            if (arg.typeCode() == NT_STRING) {
                expr = cve ?? sql;
            } else if (arg.typeCode() == NT_HASH && exists arg.as) {
                hash<auto> aliases = {};
                expr = cmd.code(cve, arg - "as", \aliases);
            } else {
                expr = sql;
            }
            info.last_expr_kind = (cop == COP_AS) ? cve_kind : SQL_EXPR_SIMPLE;
            return sql;
        }
        string sql;
        if (cmd.withcolumn) {
            # the operator is given the query and the column designator, so it can use the type of the column
            sql = cmd.code(cve, arg, info, column);
        } else {
            sql = cmd.code(cve, arg);
        }
        if (ArithmeticCops{cop}) {
            info.last_expr_kind = SQL_EXPR_ARITH;
        } else if (ConcatCops{cop}) {
            info.last_expr_kind = SQL_EXPR_CONCAT;
        } else if (cop == COP_DISTINCT) {
            info.last_expr_kind = cve_kind;
        } else {
            info.last_expr_kind = SQL_EXPR_SIMPLE;
        }
        expr = sql;
        return sql;
    }

    #! returns the SQL for a column designator
    /** @param info the query information
        @param column_name the column designator
        @param prefer_column if @ref True "True", a designator that is both a column of the table and a column alias
        of the query names the column, as in SQL; used for where clauses (issue #1747)
    */
    private string getColumnNameIntern(reference<hash<QueryInfo>> info, string column_name, bool prefer_column = False) {
        info.last_expr_kind = SQL_EXPR_SIMPLE;
        # remove any disposable unique prefix
        column_name =~ s/^[0-9]+://;

        bool use_prefix = info.join_map.toBool() || exists info.column_prefix;
        # a literal column of this table (including one whose name contains a dot or starts with "_") takes
        # precedence over alias splitting and the technical-name fallback, matching getWhereColumnIntern() (qore#9785)
        bool has_own_column = !info.subquery_column_map && columns.hasKey(column_name);

        # see if we have a table.column spec (including aliases starting with "_", such as "_o.b")
        *string table_prefix = has_own_column ? NOTHING : (column_name =~ x/^(\w+)\..+/)[0];
        # the table or alias of the column for SQL
        *string table_prefix_sql;
        # the table whose column SQL name map governs this column (qore#10444)
        AbstractTable col_table = self;
        if (table_prefix) {
            if (!info.join_map{table_prefix}) {
                throw "COLUMN-ERROR", sprintf("%s: query references unknown alias %y in %y; known aliases in this "
                    "query: %s", getDesc(), table_prefix, column_name,
                    exists info.join_map
                        ? DataProvider::AbstractDataProvider::getErrorNames(keys info.join_map)
                        : "null");
            }
            col_table = info.join_map{table_prefix};
            # remove table alias from column name
            splice column_name, 0, table_prefix.length() + 1;
            # the alias is an identifier in SQL, as in the join
            table_prefix_sql = getSqlIdentifier(table_prefix);

            if (column_name != "*" && !col_table.describeIntern().hasKey(column_name)
                && !info.pseudo_column_map{column_name})
                throw "COLUMN-ERROR", sprintf("%s: query references unknown column \"%s.%s\" (%y is aliased to "
                    "table %y); known columns: %y", getDesc(), table_prefix, column_name, table_prefix,
                    col_table.getMessageName(),
                    keys col_table.describeIntern());
        } else if (info.pseudo_column_map{column_name} && !(prefer_column && has_own_column)) {
            if (info.pseudo_column_map{column_name}.typeCode() == NT_STRING) {
                # substitute aliases with their actual definition, re-binding any expression arguments (qore#9798)
                info.last_expr_kind = info.pseudo_column_kind{column_name} ?? SQL_EXPR_SIMPLE;
                bool has_expr_args = exists info.pseudo_column_args{column_name};
                if (has_expr_args) {
                    info.args += info.pseudo_column_args{column_name};
                }
                column_name = info.pseudo_column_map{column_name};
                # issue #6332: DISTINCT applies to the select list, so where an alias of a distinct column is used
                # in an expression (a where clause or group by), it stands for the column, which already has its
                # table prefix in a join
                if (column_name =~ /^distinct\s+/i) {
                    return regex_subst(column_name, "^distinct\\s+", "", RE_Caseless);
                }
                if (has_expr_args) {
                    return column_name;
                }
            } else if (!getPseudoColumnHash(){column_name}) {
                # a reference to an alias is the alias as an SQL identifier, as the select list gives it, never its
                # text (qore#6574); a pseudocolumn of the database (ex: rownum) is given as the driver names it
                column_name = getAliasSqlName(column_name);
            }
            # issue #4214: use table prefixes in a join for pseudocolumns
            return use_prefix ? sprintf("%s.%s", getSqlName(), column_name) : column_name;
        } else if (!has_own_column && column_name =~ /^_/) {
            # return the name if it's a "technical name" (starts with "_", without a table.column prefix and not a
            # column or declared alias of this query), as an identifier, so that it cannot change the SQL
            return getColumnSqlName(column_name);
        } else if (info.subquery_column_map) {
            if (!info.subquery_column_map.hasKey(column_name) && !info.pseudo_column_map{column_name}) {
                throw "COLUMN-ERROR", sprintf("%s: query references unknown column %y; known columns from subquery: "
                    "%y", getDesc(), column_name, keys info.subquery_column_map);
            }
        } else {
            # issue #738: the columns of a column operator in a join column are given with the joined table's alias
            table_prefix_sql = info.column_prefix ?? getSqlName();
            if (column_name == "*") {
                use_prefix = asteriskRequiresPrefix();
            } else if (!columns.hasKey(column_name) && !info.pseudo_column_map{column_name}) {
                throw "COLUMN-ERROR", sprintf("%s: query references unknown column \"%s.%s\"; known columns: %y; "
                    "known column aliases: %y", getDesc(), table_prefix_sql, column_name, columns.keys(),
                    keys info.pseudo_column_map);
            }
        }

        # ensure that reserved words and names that are not ordinary names are properly quoted
        if (column_name != "*") {
            if (!table_prefix && info.subquery_column_map && info.subquery_column_map.hasKey(column_name)
                    && !info.subquery_column_map{column_name}) {
                column_name = getAliasSqlName(column_name);
            } else {
                column_name = col_table.getColumnSqlName(column_name);
            }
        }

        return use_prefix ? sprintf("%s.%s", table_prefix_sql, column_name) : column_name;
    }

    #! returns @ref True if the database requires a wildcard \c "*" to be prefixed with the table name when it appears with other column arguments in a select statement
    private bool asteriskRequiresPrefix() {
        return False;
    }

    private getSelectWhereSqlIntern(reference<hash<QueryInfo>> info, reference<string> sql) {
        if (info.query_hash."where") {
            sql += getWhereClauseIntern(\info, info.query_hash."where");
        }
    }

    private *string getWhereClause(*auto cond, reference<list<auto>> args, *string cprefix,
            *hash<string, AbstractTable> join_map) {
        hash<QueryInfo> info = <QueryInfo>{
            "table": self,
            "query_hash": {
                "where": cond,
            },
            "args": args ?? (),

            "join_map": join_map,
            "pseudo_column_map": {} + getPseudoColumnHash(),
            "expression_map": getExpressionMap(),

            # backwards-compatibility
            "where_operator_map": getWhereOperatorMap(),
            "column_operator_map": getColumnOperatorMap(),
        };
        on_success args = info.args;
        return getWhereClauseIntern(\info, info.query_hash."where", cprefix);
    }

    #! Returns the SQL of the condition of a where expression, without the \c where keyword
    private:internal *string getWhereExpressionConditionIntern(reference<hash<QueryInfo>> info,
            hash<DataProviderExpression> cond, *string cprefix) {
        return getExpressionIntern(\info, ER_Search, cond, AbstractDataProviderTypeMap."bool");
    }

    private *string getExpressionIntern(reference<hash<QueryInfo>> info, int role,
            hash<DataProviderExpression> cond, AbstractDataProviderType expected_type) {
        # an expression that is not valid in its encoding is not known: a UTF-16 one raised ENCODING-CONVERSION-ERROR
        # in the lookup (qore#9006)
        *hash<auto> exp = DataProvider::AbstractDataProvider::isEncodingInvalid(cond.exp)
            ? NOTHING
            : info.expression_map{cond.exp} ?? info.expression_map{OperatorAliasMap{cond.exp}};
        if (!exp) {
            throw "SQLUTIL-EXPRESSION-ERROR", sprintf("expression references unknown expression %s; supported "
                "expressions: %y", DataProvider::AbstractDataProvider::getErrorName(cond.exp),
                keys info.expression_map);
        }

        AbstractDataProvider::verifyExpression(role, exp.exp, LC_All, expected_type, cond);
        if (!exists exp.code) {
            # Metadata-only entry: this op has no native SQL push-down on this backend
            # (e.g. regex on MSSQL/Firebird). Fail strictly rather than silently
            # falling back to a per-row client-side filter that would scale poorly on
            # large tables. Callers wanting to opt into a residual client-side filter
            # can split the where clause via
            # @ref AbstractDataProvider::splitPushdownableExpression() before passing it
            # to the table.
            AbstractTable::throwNotPushdownable(cond.exp);
        }
        if (map True, cond.args, $1 instanceof list<auto>) {
            return getListExpressionIntern(exp.code, \info, role, getBindExpressionImpl(info, cond));
        }
        return renderSqlExpression(exp.code, \info, role, getBindExpressionImpl(info, cond));
    }

    #! Returns the SQL of an expression with a list among its arguments, which an error describes by its name and column
    private:internal *string getListExpressionIntern(code c, reference<hash<QueryInfo>> info, int role,
            hash<DataProviderExpression> exp) {
        *hash<ListValueContext> ctx = info.list_context;
        on_exit info.list_context = ctx;
        info.list_context = <ListValueContext>{
            "table": self,
            "op": exp.exp,
            "column": (map $1.field, exp.args, $1 instanceof hash<DataProviderFieldReference>)[0],
        };
        return c(\info, role, exp.args);
    }

    #! Returns @ref True "True" if a list is one argument for the column that it is given for
    /** This is only so for a list whose only element is a list, given for a column that takes a list as its value
        (such as an array column of PostgreSQL) with a driver that binds one: the inner list is the argument

        @param info the query information with the operator and the column in \c list_context
        @param value the list

        @return @ref True "True" if the inner list can be bound as one argument

        @since %SqlUtil 3.25.0
    */
    final bool takesListArgument(hash<QueryInfo> info, list<auto> value) {
        return value.size() == 1 && value[0].typeCode() == NT_LIST && bindsListArgumentImpl()
            && isListColumnIntern(info);
    }

    #! Returns the description of the exception for a list given where one value is bound
    /** The message has the column, the operator and the number of elements, and never a value of the list

        @param info the query information with the operator and the column in \c list_context
        @param column the column if \c list_context has none
        @param size the number of elements of the list

        @return the description

        @since %SqlUtil 3.25.0
    */
    final string getListValueErrorDesc(hash<QueryInfo> info, *string column, int size) {
        *hash<ListValueContext> ctx = info.list_context;
        column = ctx.column ?? column;
        string desc = getDesc() + ": ";
        if (exists column) {
            desc += sprintf("column %s: ", DataProvider::AbstractDataProvider::getErrorName(column));
        }
        string op = exists ctx ? DataProvider::AbstractDataProvider::getErrorName(ctx.op) : "\"==\"";
        string given = sprintf("a list with %d element%s was given", size, size == 1 ? "" : "s");
        if (ctx.op == ListAssignmentOp) {
            return desc + sprintf("operator %s in the set clause of an update assigns one value to the column; %s", op,
                given);
        }
        if (isListColumnIntern(info)) {
            return desc + sprintf("operator %s does not take an array column; %s", op, given);
        }
        if (ctx.op == DP_SEARCH_OP_IN || ctx.op == DP_OP_NOT_IN) {
            return desc + sprintf("operator %s takes a list of single values; %s as one of them", op, given);
        }
        desc += sprintf("operator %s takes a single value; %s", op, given);
        if (exists ctx && !ListComparisonOps{ctx.op}) {
            return desc;
        }
        # find() and the rows of a bulk update, whose query information has no table, compare with single values
        return desc + (info.table ? "; use op_in() to compare with each value of a list" : "; give one value");
    }

    #! Returns @ref True "True" if the column in \c info.list_context takes a list as its value
    private:internal bool isListColumnIntern(hash<QueryInfo> info) {
        *string column = info.list_context.column;
        if (!exists column) {
            return False;
        }
        *AbstractColumn col;
        if (info.list_context.exact_name) {
            Columns cols = describeIntern();
            if (cols.hasKey(column)) {
                col = cols.memberGate(column);
            }
        } else {
            col = getWhereColumnIntern(info, column, info.list_context.column_prefix);
        }
        return col ? columnTakesListImpl(col) : False;
    }

    #! Returns @ref True "True" if a value of the column is a list, such as for an array column
    /** A driver with such columns overrides this method and @ref bindsListArgumentImpl()

        @since %SqlUtil 3.25.0
    */
    private bool columnTakesListImpl(AbstractColumn col) {
        return False;
    }

    #! Returns @ref True "True" if the driver binds a list as one argument
    /** The answer applies to the columns for which @ref columnTakesListImpl() returns @ref True "True"

        @since %SqlUtil 3.25.0
    */
    private bool bindsListArgumentImpl() {
        return False;
    }

    #! throws \c SQLUTIL-EXPRESSION-NOT-PUSHDOWNABLE for an expression that has no SQL on this database
    private static throwNotPushdownable(string exp) {
        throw "SQLUTIL-EXPRESSION-NOT-PUSHDOWNABLE",
            sprintf("operator %y is declared in this provider's expression map but has no native SQL "
                "push-down on this backend; rewrite the predicate using ops the backend supports, or "
                "use a backend with native support for this op", exp);
    }

    private *string getWhereClauseIntern(reference<hash<QueryInfo>> info, *auto cond, *string cprefix) {
        *string sql = getWhereConditionIntern(\info, cond, cprefix);
        if (sql) {
            return " where " + sql;
        }
    }

    #! Returns the SQL of a where condition, without the \c where keyword, or @ref nothing if it gives no condition
    /** For a driver that adds a condition of its own to the where clause of a select (ex: Oracle before 12c, which
        limits the rows of a select with \c ROWNUM in its where clause)

        @param info the query information; the arguments of the condition are added to its \c args
        @param cond the where condition: a where hash, a list of where hashes or a where expression
        @param cprefix the table or alias prefix of the columns, if any

        @return the SQL of the condition, or @ref nothing if it gives no condition

        @since %SqlUtil 3.11.0
    */
    private *string getWhereConditionIntern(reference<hash<QueryInfo>> info, *auto cond, *string cprefix) {
        if (!cond) {
            return;
        }
        if (!columns) {
            l.lock();
            on_exit l.unlock();
            getColumnsUnlocked();
        } else {
            prepareCatalogName();
        }
        if (cond instanceof hash<DataProviderExpression>) {
            return getWhereExpressionConditionIntern(\info, cast<hash<DataProviderExpression>>(cond), cprefix);
        }
        if (!exists info.args) {
            info.args = ();
        }
        *list<string> wl;
        # for backwards-compatibility, return an "or" clause of all the "and" clauses for a list of hashes
        if (cond instanceof list) {
            foreach auto c in (cond) {
                *list<string> owl;
                if (c.typeCode() != NT_HASH) {
                    throw "WHERE-ERROR", sprintf("expected \"hash\" in \"where\" list; got type %y instead",
                        c.fullType());
                }
                # pass the hash through without coercing to plain "hash": that conversion recursively strips
                # nested runtime types, destroying hash<DataProviderExpression> sub-wheres in operator
                # arguments (e.g. op_in_select() subquery hashes)
                owl = getWhereClauseListIntern(\info, c, cprefix);
                if (owl) {
                    wl += "(" + (foldl $1 + " and " + $2, owl) + ")";
                }
            }
            if (wl) {
                return foldl $1 + " or " + $2, wl;
            }
        } else {
            if (cond.typeCode() != NT_HASH) {
                throw "WHERE-ERROR", sprintf("expected \"hash\" or \"list\" in \"where\" argument; got type %y "
                    "instead", cond.fullType());
            }
            # no plain-"hash" coercion here either; see the comment in the list branch above
            wl = getWhereClauseListIntern(\info, cond, cprefix);
            if (wl) {
                return foldl $1 + " and " + $2, wl;
            }
        }
    }

    #! Evaluates a where or having expression after its column operand has been rendered, capturing the operand's
    #! bound arguments for operators that repeat the operand (e.g. OP_NE, Firebird split OP_IN) and removing them if
    #! the operator drops the operand (e.g. op_in(()) -> "1 != 1") (qore#9798)
    private:internal string evalWhereExpressionIntern(reference<hash<QueryInfo>> info, int col_arg_start, string cn,
            auto we, *string column_name, *string cprefix) {
        *list<auto> col_args = info.args.size() > col_arg_start ? info.args[col_arg_start..] : NOTHING;
        *list<auto> prev_where_col_args = info.where_col_args;
        bool prev_where_col_dropped = info.where_col_dropped;
        info.where_col_args = col_args;
        info.where_col_dropped = False;
        on_exit {
            info.where_col_args = prev_where_col_args;
            info.where_col_dropped = prev_where_col_dropped;
        }
        string expr = doWhereExpressionIntern(\info, cn, we, column_name, cprefix);
        # If the operator dropped the column operand (e.g. op_in(()) -> "1 != 1"), remove its unused bound args
        if (col_args && info.where_col_dropped) {
            splice info.args, col_arg_start, col_args.size();
        }
        return expr;
    }

    private *list<string> getWhereClauseListIntern(reference<hash<QueryInfo>> info, *hash<auto> cond, *string cprefix) {
        if (!cond) {
            return;
        }

        list<string> rv = ();
        foreach hash<auto> i in (cond.pairIterator()) {
            int col_arg_start = info.args.size();
            string cn = cprefix && !info.join_map
                ? sprintf("%s.%s", cprefix, getColumnSqlName(regex_subst(i.key, "^[0-9]+:", "")))
                : getColumnNameIntern(\info, i.key, True);
            rv += evalWhereExpressionIntern(\info, col_arg_start, cn, i.value, i.key, cprefix);
        }
        return rv;
    }

    #! Returns the column that a column designator in a where clause names, if it names a column of a table
    /** @param info the query information
        @param column_name the column designator as given in the where clause, such as \c "name", \c "t2.name" or
        \c "1:name"
        @param cprefix the alias of this table when the where clause is a join condition of this table

        @return the column, or @ref nothing if the designator names a column alias, a column of a subquery or no
        column

        @note the columns of this table are read before a where clause is made, so this method does not query the
        database for this table; it may for a joined table whose columns have not been read yet

        @since SqlUtil 3.11.0
    */
    private *AbstractColumn getWhereColumnIntern(hash<QueryInfo> info, string column_name, *string cprefix) {
        # remove any disposable unique prefix
        column_name =~ s/^[0-9]+://;
        Columns own_cols = describeIntern();
        # a literal column of this table (including one whose name contains a dot or starts with "_") takes
        # precedence over alias splitting, matching getColumnNameIntern() (qore#9785)
        if (!info.subquery_column_map && own_cols.hasKey(column_name)) {
            return own_cols.memberGate(column_name);
        }
        *string table_prefix = (column_name =~ x/^(\w+)\..+/)[0];
        if (table_prefix) {
            if (info.join_map{table_prefix}) {
                splice column_name, 0, table_prefix.length() + 1;
                Columns cols = info.join_map{table_prefix}.describeIntern();
                if (cols.hasKey(column_name)) {
                    return cols.memberGate(column_name);
                }
            }
            return;
        }
        if (cprefix) {
            if (own_cols.hasKey(column_name)) {
                return own_cols.memberGate(column_name);
            }
        } else if (!info.pseudo_column_map{column_name} && !info.subquery_column_map && own_cols.hasKey(column_name)) {
            return own_cols.memberGate(column_name);
        }
    }

    #! Returns the SQL comparing a column with a value in a where clause, or @ref nothing to use the operator as given
    /** The default implementation returns @ref nothing; a database whose comparison depends on the column's type,
        such as to bind a value in the column's type so that an index on the column can be used, overrides it

        @param info the query information; a value bound in the returned SQL is appended to \c info.args
        @param cn the column as given in the SQL
        @param column_name the column designator as given in the where clause; see getWhereColumnIntern()
        @param cprefix the alias of this table when the where clause is a join condition of this table
        @param op the operator code, such as @ref SqlUtil::OP_GT "OP_GT"; @ref SqlUtil::OP_EQ "OP_EQ" for a value
        given without an operator
        @param arg the argument of the operator

        @return the SQL of the comparison, or @ref nothing to use the operator's own code

        @since SqlUtil 3.11.0
    */
    private *string getWhereColumnComparisonIntern(reference<hash<QueryInfo>> info, string cn, string column_name,
            *string cprefix, string op, auto arg) {
    }

    private string doWhereExpressionIntern(reference<hash<QueryInfo>> info, string cn, auto we, *string column_name,
            *string cprefix) {
        # an object is a value for the driver, also if its class has a typeCode() method of its own
        int wt = Qore::type(we) == Type::Object ? NT_OBJECT : we.typeCode();
        if (wt == NT_HASH) {
            if (we.hasKey("cop")) {
                *hash<auto> psm_copy = info.pseudo_column_map;
                string val = doColumnOperatorIntern(\info, we);
                if (psm_copy != info.pseudo_column_map) {
                    throw "WHERE-ERROR", sprintf("%s: cannot use column operator function %y in the where clause "
                        "with column alias specifications", getDesc(), we.cop);
                }
                return sprintf("%s = %s", cn, val);
            }

            if (!we.op) {
                throw "WHERE-ERROR", sprintf("%s: argument to key %y is a hash without an \"op\" key: %s", getDesc(),
                    cn, DataProvider::AbstractDataProvider::getErrorValue(we));
            }

            # an operator that is not valid in its encoding is no operator: a UTF-16 one raised
            # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
            *hash<auto> cmd = DataProvider::AbstractDataProvider::isEncodingInvalid(we.op)
                ? NOTHING
                : info.where_operator_map{we.op};
            if (!cmd) {
                throw "WHERE-ERROR", sprintf("%s: operator hash for key %y has unknown operator %s: expecting one "
                    "of: %y (operator hash: %s)", getDesc(), cn,
                    getErrorNameValue(we.op), keys info.where_operator_map,
                    DataProvider::AbstractDataProvider::getErrorValue(we));
            }

            # issue #2363: an operator that applies a column operator to the column, such as op_trunc_date(), whose
            # result is compared with the operator's value or operator hash; the database's own implementation of
            # the column operator is used
            if (cmd.column_cop) {
                if (we.arg.typeCode() != NT_HASH || !we.arg.hasKey("arg")) {
                    throw "WHERE-ERROR", sprintf("%s: operator hash for key %y expects a hash with \"cop_arg\" and "
                        "\"arg\" keys as its argument; got %s instead", getDesc(), cn,
                        DataProvider::AbstractDataProvider::getErrorValue(we.arg));
                }
                int cop_arg_start = info.args.size();
                string ccn = doColumnOperatorIntern(\info, cmd.column_cop, we.arg.cop_arg, cn, column_name);
                replayColumnOperatorArgsIntern(\info, cmd.column_cop, we.arg.cop_arg, info.where_col_args);
                *list<auto> cop_args = info.args.size() > cop_arg_start ? info.args[cop_arg_start..] : NOTHING;
                if (cop_args) {
                    *list<auto> prev_where_col_args = info.where_col_args;
                    info.where_col_args = (prev_where_col_args ?? ()) + cop_args;
                    on_exit info.where_col_args = prev_where_col_args;
                    string expr = doWhereExpressionIntern(\info, ccn, we.arg.arg, NOTHING, cprefix);
                    if (info.where_col_dropped) {
                        splice info.args, cop_arg_start, cop_args.size();
                    }
                    return expr;
                }
                return doWhereExpressionIntern(\info, ccn, we.arg.arg, NOTHING, cprefix);
            }

            if (cmd.recursive) {
                cn = doWhereExpressionIntern(\info, cn, we.arg, column_name, cprefix);
                delete we.arg;
            } else if (cmd.argcolumn) {
                if (!we.arg || we.arg.typeCode() != NT_STRING)
                    throw "WHERE-ERROR", sprintf("%s: operator hash for key %y expects a string column name; got "
                        "type %y instead", getDesc(), cn, we.arg.type());
                we.arg = getColumnNameIntern(\info, we.arg);
            } else if (column_name && Qore::type(we.arg) != Type::Object) {
                *string sql = getWhereColumnComparisonIntern(\info, cn, column_name, cprefix, we.op, we.arg);
                if (exists sql) {
                    return sql;
                }
            }

            # the operator describes a list given as one value; op_in() binds none
            if (we.arg instanceof list<auto> && we.op != OP_IN && (!SeveralValueOps{we.op}
                || we.arg[0] instanceof list<auto> || we.arg[1] instanceof list<auto>
                || we.arg[2] instanceof list<auto>)) {
                info.list_context = <ListValueContext>{"table": self, "op": we.op, "column": column_name,
                    "column_prefix": cprefix};
            }
            return cmd.code(\info, cn, we.arg);
        }
        if (we === NULL || !exists we) {
            return sprintf("%s is null", cn);
        }
        if (column_name && wt != NT_OBJECT) {
            *string sql = getWhereColumnComparisonIntern(\info, cn, column_name, cprefix, OP_EQ, we);
            if (exists sql) {
                return sql;
            }
        }
        if (wt == NT_LIST) {
            info.list_context = <ListValueContext>{"table": self, "op": OP_EQ, "column": column_name,
                "column_prefix": cprefix};
            we = sqlutil_list_argument(info, cn, we);
        }
        push info.args, we;
        return sprintf("%s = %v", cn);
    }

    string getOrClause(reference<hash<QueryInfo>> info, list<auto> arglist) {
        list<string> l = ();
        foreach hash<auto> h in (arglist) {
            string str = getOrClause(\info, h);
            if (str) {
                l += str;
            }
        }
        return l ? ("(" + (foldl $1 + " or " + $2, l) + ")") : "";
    }

    string getOrClause(reference<hash<QueryInfo>> info, hash<auto> arg) {
        *list<string> wl = getWhereClauseListIntern(\info, arg);
        return wl ? ("(" + (foldl $1 + " and " + $2, wl) + ")") : "";
    }

    private doSelectOrderBySqlIntern(reference<hash<QueryInfo>> info, reference<string> sql, list<auto> coll) {
        list<auto> ce = getOrderByListIntern(\info, coll);
        list<string> ol;
        for (int i = 0; i < ce.size(); ++i) {
            string entry = ce[i];
            if (info.query_hash.desc || info.query_hash.orderbydesc{entry}
                    || info.query_hash.orderbydescidx{i}) {
                entry += " desc";
            }
            if (info.query_hash.orderbynulls{i}) {
                entry += " nulls " + info.query_hash.orderbynulls{i};
            }
            ol += entry;
        }
        sql += " order by " + (foldl $1 + ", " + $2, ol);
    }

    #! deletes rows in the table matching the condition and returns the count of rows deleted; the transaction is committed if successful, if an error occurs then it is rolled back
    /** @par Example:
        @code{.py}
int dcnt = table.delCommit(("name": name));
        @endcode

        @param cond a hash of conditions for the where clause; see @ref where_clauses for more information
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return the count of rows deleted

        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports

        @throw WHERE-ERROR unknown operator or invalid arguments given in the cond hash for the where clause

        @see delete(*hash)
        */
    int delCommit(hash<auto> cond, reference<string> sql, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        return delIntern(cond, \sql, opt);
    }

    #! @ref SqlUtil::AbstractTable::delCommit() variant
    int delCommit(hash<auto> cond, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        return delIntern(cond, NOTHING, opt);
    }

    #! @ref SqlUtil::AbstractTable::delCommit() variant
    int delCommit(hash<auto> cond, reference<string> sql) {
        on_success ds.commit();
        on_error ds.rollback();
        return delIntern(cond, \sql);
    }

    #! @ref SqlUtil::AbstractTable::delCommit() variant
    int delCommit(hash<auto> cond) {
        on_success ds.commit();
        on_error ds.rollback();
        return delIntern(cond);
    }

    #! @ref SqlUtil::AbstractTable::delCommit() variant
    int delCommit() {
        on_success ds.commit();
        on_error ds.rollback();

        return delIntern();
    }

    #! deletes rows in the table matching the condition and returns the count of rows deleted; no transaction management is performed with this method
    /** @par Example:
        @code{.py}
int dcnt = table.del(("name": name));
        @endcode

        @param cond a hash of conditions for the where clause; see @ref where_clauses for more information
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return the count of rows deleted

        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports

        @throw WHERE-ERROR unknown operator or invalid arguments given in the cond hash for the where clause

        @see delCommit(*hash)
    */
    int del(hash<auto> cond, reference<string> sql, hash<auto> opt) {
        return delIntern(cond, \sql, opt);
    }

    #! @ref SqlUtil::AbstractTable::del() variant
    int del(hash<auto> cond, hash<auto> opt) {
        return delIntern(cond, NOTHING, opt);
    }

    #! @ref SqlUtil::AbstractTable::del() variant
    int del(hash<auto> cond, reference<string> sql) {
        return delIntern(cond, \sql);
    }

    #! @ref SqlUtil::AbstractTable::del() variant
    int del(hash<auto> cond) {
        return delIntern(cond);
    }

    #! @ref SqlUtil::AbstractTable::del() variant
    int del() {
        return delIntern();
    }

    #! deletes rows in the table matching the condition and returns the count of rows deleted; no transaction management is performed with this method
    /** @par Example:
        @code{.py}
hash<SqlResultInfo> info = table.delWithInfo({"name": name});
        @endcode

        @param cond a hash of conditions for the where clause; see @ref where_clauses for more information
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return a hash where the \c result key is the count of rows deleted

        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports

        @throw WHERE-ERROR unknown operator or invalid arguments given in the cond hash for the where clause

        @since SqlUtil 1.7
    */
    hash<SqlResultInfo> delWithInfo(hash<auto> cond, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = delIntern(cond, \rv.sql, opt, \rv.args);
        return rv;
    }

    #! Parses a DPQL search expression string for this table
    /** A comparison used as an operand of another comparison is parenthesized on PostgreSQL, MySQL, SQLite and
        Firebird and raises \c EXPRESSION-ERROR on Oracle and SQL Server.

        @param dpql the DPQL search expression to parse; field references must match table columns

        @return the parsed expression

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference
        @throw SQLUTIL-EXPRESSION-ERROR invalid or unsupported expression

        @since %SqlUtil 3.0.0
    */
    hash<DataProviderExpression> parseDpqlSearchExpression(string dpql) {
        return parseDpqlExpressionIntern(dpql, ER_Search, AbstractDataProviderTypeMap."bool");
    }

    #! Parses a DPQL field expression string for this table
    /** @param dpql the DPQL field expression to parse; field references must match table columns
        @param target_column optional target column for type validation, for example an update assignment target

        @return the parsed expression

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference
        @throw SQLUTIL-EXPRESSION-ERROR invalid or unsupported expression

        @since %SqlUtil 3.0.0
    */
    hash<DataProviderExpression> parseDpqlFieldExpression(string dpql, *string target_column) {
        AbstractDataProviderType expected_type = target_column ? getColumnDataType(target_column)
            : AbstractDataProviderTypeMap."any";
        return parseDpqlExpressionIntern(dpql, ER_Field, expected_type);
    }

    #! Parses a hash of DPQL update assignment expressions for this table
    /** @param set hash of target column names to DPQL field expression strings

        @return a set hash suitable for @ref update() or @ref updateCommit()

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference
        @throw SQLUTIL-EXPRESSION-ERROR invalid or unsupported expression

        @since %SqlUtil 3.0.0
    */
    hash<auto> parseDpqlUpdateSet(hash<string, string> set) {
        hash<auto> rv = {};
        HashIterator i(set);
        while (i.next()) {
            string key = i.getKey();
            rv{key} = parseDpqlFieldExpression(i.getValue(), key);
        }
        return rv;
    }

    #! Parses a hash of aliased DPQL select expressions for this table
    /** @param columns hash of output column aliases to DPQL field expression strings

        @return a column list suitable for the \c "columns" key in a @ref select_option_hash "select option hash"

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference
        @throw SQLUTIL-EXPRESSION-ERROR invalid or unsupported expression

        @since %SqlUtil 3.0.0
    */
    list<auto> parseDpqlSelectColumns(hash<string, string> columns) {
        list<auto> rv = ();
        HashIterator i(columns);
        while (i.next()) {
            rv += <DataProviderExpression>{
                "exp": COP_AS,
                "args": (
                    parseDpqlFieldExpression(i.getValue()),
                    i.getKey(),
                ),
            };
        }
        return rv;
    }

    #! Converts DPQL select options into a regular select option hash
    /** Converts the following optional keys:
        - \c "columns_dpql": a hash of output column aliases to DPQL field expression strings
        - \c "where_dpql": a DPQL search expression string

        @param select_hash a select option hash with optional DPQL extension keys

        @return a regular @ref select_option_hash "select option hash"

        @throw OPTION-ERROR \c "columns_dpql" is combined with \c "columns" or \c "where_dpql" is combined with
        \c "where"
        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference
        @throw SQLUTIL-EXPRESSION-ERROR invalid or unsupported expression

        @since %SqlUtil 3.0.0
    */
    *hash<auto> prepareDpqlSelectHash(*hash<auto> select_hash) {
        if (!select_hash) {
            return NOTHING;
        }

        bool has_columns_dpql = select_hash.hasKey("columns_dpql");
        bool has_where_dpql = select_hash.hasKey("where_dpql");
        if (!has_columns_dpql && !has_where_dpql) {
            return select_hash;
        }
        if (has_columns_dpql && select_hash.hasKey("columns")) {
            throw "OPTION-ERROR", sprintf("%s: \"columns\" and \"columns_dpql\" select options are mutually "
                "exclusive", getDesc());
        }
        if (has_where_dpql && select_hash.hasKey("where")) {
            throw "OPTION-ERROR", sprintf("%s: \"where\" and \"where_dpql\" select options are mutually exclusive",
                getDesc());
        }

        hash<auto> rv = {};
        HashIterator i(select_hash);
        while (i.next()) {
            string key = i.getKey();
            if (key != "columns_dpql" && key != "where_dpql") {
                rv{key} = i.getValue();
            }
        }
        if (has_columns_dpql) {
            rv.columns = parseDpqlSelectColumns(cast<hash<string, string>>(select_hash.columns_dpql));
        }
        if (has_where_dpql) {
            rv.where = parseDpqlSearchExpression(cast<string>(select_hash.where_dpql));
        }
        return rv;
    }

    #! returns a hash representing the row in the table that matches the DPQL select option hash; if more than one row would be returned an exception is raised
    /** @par Example:
        @code{.py}
*hash<auto> h = table.selectRowDpql({
    "columns_dpql": {"next_counter": "@counter + 1"},
    "where_dpql": "@id == 1",
});
        @endcode

        @param sh a select option hash with optional DPQL extension keys; see @ref prepareDpqlSelectHash()
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return a hash representing the row in the table that matches the argument hash; if more than one row would
        be returned an exception is raised

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint
        @throw DBI-SELECT-ROW-ERROR more than 1 row retrieved from the server
        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 3.0.0
    */
    *hash<auto> selectRowDpql(*hash<auto> sh, *hash<auto> opt) {
        return selectRowIntern(prepareDpqlSelectHash(sh), NOTHING, opt);
    }

    #! returns a hash with a result representing the row in the table that matches the DPQL select option hash; if more than one row would be returned an exception is raised
    /** @param select_hash a select option hash with optional DPQL extension keys; see @ref prepareDpqlSelectHash()
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return an info hash; the \c result key will contain a hash representing the row in the table that matches the
        argument hash; if more than one row would be returned an exception is raised

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint
        @throw DBI-SELECT-ROW-ERROR more than 1 row retrieved from the server
        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 3.0.0
    */
    hash<SqlResultInfo> selectRowDpqlWithInfo(*hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = selectRowIntern(prepareDpqlSelectHash(select_hash), \rv.sql, opt, \rv.args);
        return rv;
    }

    #! returns a list of hashes representing the rows in the table that match the DPQL select option hash
    /** @param sh a select option hash with optional DPQL extension keys; see @ref prepareDpqlSelectHash()
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return a list of hashes representing the rows in the table that match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint
        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 3.0.0
    */
    *list<auto> selectRowsDpql(*hash<auto> sh, *hash<auto> opt) {
        return selectRowsIntern(prepareDpqlSelectHash(sh), NOTHING, opt);
    }

    #! returns a hash with a result key assigned to a list of hashes representing the rows in the table that match the DPQL select option hash
    /** @param select_hash a select option hash with optional DPQL extension keys; see @ref prepareDpqlSelectHash()
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return an info hash; the \c result key will contain a list of hashes representing the rows in the table that
        match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint
        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 3.0.0
    */
    hash<SqlResultInfo> selectRowsDpqlWithInfo(*hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = selectRowsIntern(prepareDpqlSelectHash(select_hash), \rv.sql, opt, \rv.args);
        return rv;
    }

    #! returns a hash of lists representing the columns and rows in the table that match the DPQL select option hash
    /** @param sh a select option hash with optional DPQL extension keys; see @ref prepareDpqlSelectHash()
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return a hash of lists representing the columns and rows in the table that match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint
        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 3.0.0
    */
    *hash<auto> selectDpql(*hash<auto> sh, *hash<auto> opt) {
        return selectIntern(prepareDpqlSelectHash(sh), NOTHING, opt);
    }

    #! returns a hash with a \c result key assigned to a hash of lists representing the columns and rows in the table that match the DPQL select option hash
    /** @param select_hash a select option hash with optional DPQL extension keys; see @ref prepareDpqlSelectHash()
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return a hash with the \c result key assigned to a hash of lists representing the columns and rows in the
        table that match the argument hash

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint
        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 3.0.0
    */
    hash<SqlResultInfo> selectDpqlWithInfo(*hash<auto> select_hash, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = selectIntern(prepareDpqlSelectHash(select_hash), \rv.sql, opt, \rv.args);
        return rv;
    }

    #! returns the SQL string to be executed corresponding to the DPQL select option hash with an output parameter for the select bind arguments
    /** @param sh a select option hash with optional DPQL extension keys; see @ref prepareDpqlSelectHash()
        @param args an optional reference to a list for any bind arguments

        @return the SQL that can be used to execute a select on the database corresponding to the arguments; the
        select bind arguments are returned in an output parameter

        @throw OPTION-ERROR invalid or unsupported select option
        @throw SELECT-ERROR \c 'offset' supplied without \c 'orderby' or \c 'limit', \c 'orderby' with \c 'limit' and
        \c 'offset' does not match any unique constraint
        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 3.0.0
    */
    string getSelectDpqlSql(*hash<auto> sh, *reference<list<auto>> args) {
        return getSelectSql(prepareDpqlSelectHash(sh), \args);
    }

    #! deletes rows in the table matching the given DPQL search expression; the transaction is committed if successful, if an error occurs then it is rolled back
    /** @par Example:
        @code{.py}
int dcnt = table.delDpqlCommit('@status == "inactive"');
        @endcode

        @param cond DPQL search expression for the where clause
        @param sql an optional reference to a string to return the generated SQL
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return the count of rows deleted

        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw WHERE-ERROR unknown operator or invalid arguments generated for the where clause
        @throw COLUMN-ERROR invalid column reference

        @see delDpql()

        @since %SqlUtil 3.0.0
    */
    int delDpqlCommit(string cond, reference<string> sql, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        return delIntern(parseDpqlSearchExpression(cond), \sql, opt);
    }

    #! @ref SqlUtil::AbstractTable::delDpqlCommit() variant
    int delDpqlCommit(string cond, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        return delIntern(parseDpqlSearchExpression(cond), NOTHING, opt);
    }

    #! @ref SqlUtil::AbstractTable::delDpqlCommit() variant
    int delDpqlCommit(string cond, reference<string> sql) {
        on_success ds.commit();
        on_error ds.rollback();
        return delIntern(parseDpqlSearchExpression(cond), \sql);
    }

    #! @ref SqlUtil::AbstractTable::delDpqlCommit() variant
    int delDpqlCommit(string cond) {
        on_success ds.commit();
        on_error ds.rollback();
        return delIntern(parseDpqlSearchExpression(cond));
    }

    #! deletes rows in the table matching the given DPQL search expression; no transaction management is performed with this method
    /** @par Example:
        @code{.py}
int dcnt = table.delDpql('@status == "inactive"');
        @endcode

        @param cond DPQL search expression for the where clause
        @param sql an optional reference to a string to return the generated SQL
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return the count of rows deleted

        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw WHERE-ERROR unknown operator or invalid arguments generated for the where clause
        @throw COLUMN-ERROR invalid column reference

        @see delDpqlCommit()

        @since %SqlUtil 3.0.0
    */
    int delDpql(string cond, reference<string> sql, hash<auto> opt) {
        return delIntern(parseDpqlSearchExpression(cond), \sql, opt);
    }

    #! @ref SqlUtil::AbstractTable::delDpql() variant
    int delDpql(string cond, hash<auto> opt) {
        return delIntern(parseDpqlSearchExpression(cond), NOTHING, opt);
    }

    #! @ref SqlUtil::AbstractTable::delDpql() variant
    int delDpql(string cond, reference<string> sql) {
        return delIntern(parseDpqlSearchExpression(cond), \sql);
    }

    #! @ref SqlUtil::AbstractTable::delDpql() variant
    int delDpql(string cond) {
        return delIntern(parseDpqlSearchExpression(cond));
    }

    #! deletes rows in the table matching the given DPQL search expression and returns execution info; no transaction management is performed with this method
    /** @param cond DPQL search expression for the where clause
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return a hash where the \c result key is the count of rows deleted

        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw WHERE-ERROR unknown operator or invalid arguments generated for the where clause
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 3.0.0
    */
    hash<SqlResultInfo> delDpqlWithInfo(string cond, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = delIntern(parseDpqlSearchExpression(cond), \rv.sql, opt, \rv.args);
        return rv;
    }

    #! A legacy @ref SqlUtil::AbstractTable::del() wrapper
    deprecated int delNoCommit(*hash<auto> cond, *reference<string> sql) {
        return del(cond, \sql);
    }

    #! checks the options of an update or a delete, which are @ref SqlDataCallbackOptions
    /** @param op the operation, for the error message: \c "update" or \c "delete"
        @param opt the options

        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports

        @since %SqlUtil 3.11.0
    */
    private validateDataOptionsIntern(string op, reference<*hash<auto>> opt) {
        # issue #757: the "returning" option was silently ignored, as were other unknown options
        if (exists opt.returning) {
            throw "OPTION-ERROR", sprintf("%s: the \"returning\" option is not supported with %s; it is supported "
                "only with insert", getDesc(), op);
        }
        if (opt) {
            validateOptionsIntern("OPTION-ERROR", getSqlDataCallbackOptions(), \opt);
        }
    }

    private int delIntern(*hash<auto> cond, *reference<string> sql, *hash<auto> opt, *reference<softlist<auto>> args) {
        validateDataOptionsIntern("delete", \opt);
        prepareCatalogName();
        # make query
        sql = sprintf("delete from %s", getSqlName());
        if (cond) {
            sql += getWhereClause(cond, \args);
        }

        return execData(opt, sql, args);
    }

    #! updates rows in the table matching an optional condition and returns the count of rows updated; the transaction is committed if successful, if an error occurs then it is rolled back
    /** @par Example:
        @code{.py}
int ucnt = table.updateCommit(("id": id), ("name": name));
        @endcode

        @param set the hash of values to set, key values are column names, hash values are the values to assign to
        those columns, field references (@ref DataProvider::DataProviderFieldReference), data provider expressions
        (@ref DataProvider::DataProviderExpressionInfo), or update operators (see @ref sql_uop_funcs)
        @param cond a hash of conditions for the where clause; see @ref where_clauses for more information
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return the count of rows updated

        @throw UPDATE-ERROR the set hash is empty, or a value is a list for a column that takes no array
        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports
        @throw WHERE-ERROR unknown operator or invalid arguments given in the cond hash for the where clause

        @see update()
    */
    int updateCommit(hash<auto> set, hash<auto> cond, reference<string> sql, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(set, cond, \sql, opt);
    }

    #! A @ref SqlUtil::AbstractTable::updateCommit() variant
    int updateCommit(hash<auto> set, hash<auto> cond, reference<string> sql) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(set, cond, \sql);
    }

    #! A @ref SqlUtil::AbstractTable::updateCommit() variant
    int updateCommit(hash<auto> set, hash<auto> cond, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(set, cond, NOTHING, opt);
    }

    #! A @ref SqlUtil::AbstractTable::updateCommit() variant
    int updateCommit(hash<auto> set, hash<auto> cond) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(set, cond);
    }

    #! A @ref SqlUtil::AbstractTable::updateCommit() variant
    int updateCommit(hash<auto> set) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(set);
    }

    #! updates rows in the table matching an optional condition and returns the count of rows updated; no transaction management is performed with this method
    /** @par Example:
        @code{.py}
int ucnt = table.update(("id": id), ("name": name));
        @endcode

        @param set the hash of values to set, key values are column names, hash values are the values to assign to
        those columns, field references (@ref DataProvider::DataProviderFieldReference), data provider expressions
        (@ref DataProvider::DataProviderExpressionInfo), or update operators (see @ref sql_uop_funcs)
        @param cond a hash of conditions for the where clause; see @ref where_clauses for more information
        @param sql an optional reference to a string to return the SQL generated for the select statement
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return the count of rows updated

        @throw UPDATE-ERROR the set hash is empty, or a value is a list for a column that takes no array
        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports
        @throw WHERE-ERROR unknown operator or invalid arguments given in the cond hash for the where clause

        @see updateCommit()
    */
    int update(hash<auto> set, hash<auto> cond, reference<string> sql, hash<auto> opt) {
        return updateIntern(set, cond, \sql, opt);
    }

    #! A @ref SqlUtil::AbstractTable::update() variant
    int update(hash<auto> set, hash<auto> cond, reference<string> sql) {
        return updateIntern(set, cond, \sql);
    }

    #! A @ref SqlUtil::AbstractTable::update() variant
    int update(hash<auto> set, hash<auto> cond, hash<auto> opt) {
        return updateIntern(set, cond, NOTHING, opt);
    }

    #! A @ref SqlUtil::AbstractTable::update() variant
    int update(hash<auto> set, hash<auto> cond) {
        return updateIntern(set, cond);
    }

    #! A @ref SqlUtil::AbstractTable::update() variant
    int update(hash<auto> set) {
        return updateIntern(set);
    }

    #! updates rows in the table matching an optional condition and returns an info hash with the count of rows updated; no transaction management is performed with this method
    /** @par Example:
        @code{.py}
hash<SqlResultInfo> info = table.updateWithInfo({"id": id}, {"name": name});
        @endcode

        @param set the hash of values to set, key values are column names, hash values are the values to assign to
        those columns, field references (@ref DataProvider::DataProviderFieldReference), data provider expressions
        (@ref DataProvider::DataProviderExpressionInfo), or update operators (see @ref sql_uop_funcs)
        @param cond a hash of conditions for the where clause; see @ref where_clauses for more information
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for
        more info

        @return an info hash where the \c result key is assigned to the count of rows updated

        @throw UPDATE-ERROR the set hash is empty, or a value is a list for a column that takes no array
        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports
        @throw WHERE-ERROR unknown operator or invalid arguments given in the cond hash for the where clause

        @since SqlUtil 1.7
    */
    hash<SqlResultInfo> updateWithInfo(hash<auto> set, hash<auto> cond, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = updateIntern(set, cond, \rv.sql, opt, \rv.args);
        return rv;
    }

    #! Returns whether the driver can measure text and binary values without returning their payloads
    /** @return True when getColumnByteSizes() is available
        @since SqlUtil 3.5
    */
    bool supportsColumnByteSizes() {
        return supportsColumnByteSizesImpl();
    }

    private bool supportsColumnByteSizesImpl() {
        return False;
    }

    #! Reads the uncompressed byte lengths of selected text or binary columns from at most one row
    /** No payload is returned to the caller. The driver must avoid decompressing or materializing
        large values merely to measure them. This measures values in the database encoding, not
        physical relation, index, transaction-log or allocator overhead.

        @param columns 1 to 256 distinct, literal database column names; not SQL expressions
        @param cond nonempty SqlUtil selection expected to identify at most one row
        @return a hash keyed by the supplied names, with NOTHING for SQL NULL, or NOTHING if no row matches
        @throw COLUMN-BYTE-SIZE-ERROR for invalid arguments, unsupported native types or ambiguous selection
        @throw UNSUPPORTED-OPERATION if the driver cannot supply bounded payload-free measurement
        @throw DBI-ERROR for missing columns or unsupported column types
        @note This method does not commit, lock rows, or impose a query deadline. The caller owns
        indexed selection, transaction deadlines and revalidation under its mutation locks. Empty
        values have size zero, distinct from SQL NULL. Returned lengths are not a resource reservation.
        @par Example
        Measure a history payload before requesting a bounded maintenance reservation:
        @code{.py}
        *hash<string, *int> sizes = table.getColumnByteSizes(("payload", "description"), {"id": 42});
        @endcode
        @since SqlUtil 3.5
    */
    *hash<string, *int> getColumnByteSizes(list<string> columns, hash<auto> cond) {
        if (!columns || columns.size() > 256 || !cond) {
            throw "COLUMN-BYTE-SIZE-ERROR", "expected bounded columns and nonempty row selection";
        }
        hash<string, bool> seen;
        foreach string column in (columns) {
            if (!column || column.size() > 128 || column.find("\0") >= 0 || seen{column}) {
                throw "COLUMN-BYTE-SIZE-ERROR", "invalid or duplicate literal column name";
            }
            seen{column} = True;
        }
        return getColumnByteSizesImpl(columns, cond);
    }

    private *hash<string, *int> getColumnByteSizesImpl(list<string> columns, hash<auto> cond) {
        throw "UNSUPPORTED-OPERATION", "payload-free column byte measurement is not supported by this driver";
    }

    #! Inspects a relation before a resumable replacement of ordinary nullable columns
    /** Returns backend identity, actual session timezone, heap size, dependencies on the
        requested columns, and non-internal UPDATE triggers with their function sources.
        Metadata is bounded by the relation's schema, never by its row count. This read-only
        inspection neither locks out writers nor authorizes dropping dependencies.
        @param names existing columns to inspect (1 to 16 distinct names)
        @return driver-specific metadata: identity, timezone, heap_bytes, columns, triggers
        @throw COLUMN-MIGRATION-ERROR invalid columns or unsupported relation layout
        @throw UNSUPPORTED-OPERATION unsupported backend
        @note Recheck under the caller's DDL lock before cutover. The caller must exclude
            writers throughout migration and accept only understood triggers/dependencies.
        @par Example
        An offline upgrader binds its durable cursor to the relation identity before adding
        nullable replacement columns and converting primary-key pages.
        @since SqlUtil 3.7
    */
    hash<auto> getColumnMigrationInfo(list<string> names) {
        if (!names || names.size() > 16) {
            throw "COLUMN-MIGRATION-ERROR", "expected 1 to 16 distinct columns";
        }
        hash<string, bool> seen;
        foreach string name in (names) {
            if (!name || seen{name}) { throw "COLUMN-MIGRATION-ERROR", "invalid or duplicate column"; }
            seen{name} = True;
        }
        return getColumnMigrationInfoImpl(names);
    }

    private hash<auto> getColumnMigrationInfoImpl(list<string> names) {
        throw "UNSUPPORTED-OPERATION", "column migration inspection is unsupported by this driver";
    }

    #! Updates declared physical routing columns with a table-scoped cooperative trigger context
    /** Business triggers must explicitly recognize the context generated by
        get_physical_placement_trigger_guard(); other triggers and all constraints remain active.
        This API does not authorize movement, discover tree ownership, bound the number of matched rows,
        or commit. The caller must hold its ownership locks and enforce its row/byte/time budget.

        @param set constant physical routing values; expressions and update operators are rejected
        @param cond nonempty row selection using ordinary SqlUtil conditions
        @param placement_columns application-declared routing columns; at most 16 distinct column names
        @return the number of rows updated
        @throw PHYSICAL-PLACEMENT-ERROR invalid routing columns, values, selection or nested context
        @throw UNSUPPORTED-OPERATION the driver does not support cooperative physical placement
        @note The caller must roll back after any exception. Context is transaction-local and is cleared
        before successful return; rollback also clears it after an aborted statement or lost connection.

        @par Example
        After admitting and locking a bounded history tree, relocate one selected member without
        changing the business timestamps maintained by cooperating triggers:
        @code{.py}
        table.updatePhysicalPlacement({"part_period": target}, {"id": id}, ("part_period",));
        @endcode
        @since SqlUtil 3.4
    */
    int updatePhysicalPlacement(hash<auto> set, hash<auto> cond, list<string> placement_columns) {
        if (!set || !cond || !placement_columns || placement_columns.size() > 16) {
            throw "PHYSICAL-PLACEMENT-ERROR", "expected nonempty values, selection and bounded routing columns";
        }
        if (ds instanceof Datasource && cast<Datasource>(ds).getAutoCommit()) {
            throw "PHYSICAL-PLACEMENT-ERROR", "physical placement requires explicit transaction management";
        }
        hash<string, bool> allowed;
        foreach string column in (placement_columns) {
            if (!column || column.size() > 128 || allowed{column}) {
                throw "PHYSICAL-PLACEMENT-ERROR", "invalid or duplicate routing column";
            }
            allowed{column} = True;
        }
        foreach hash<auto> field in (set.pairIterator()) {
            if (!allowed{field.key} || !inlist(field.value.typeCode(), (NT_DATE, NT_INT, NT_STRING))
                    || (field.value.typeCode() == NT_STRING && field.value.size() > 256)) {
                throw "PHYSICAL-PLACEMENT-ERROR", "only declared, bounded constant routing values are accepted";
            }
        }
        return updatePhysicalPlacementImpl(set, cond);
    }

    #! Driver implementation of updatePhysicalPlacement(); unsupported drivers fail before changing data
    private int updatePhysicalPlacementImpl(hash<auto> set, hash<auto> cond) {
        throw "UNSUPPORTED-OPERATION", "cooperative physical placement is not supported by this driver";
    }

    #! updates rows in the table using DPQL assignment expressions and a DPQL search expression; the transaction is committed if successful, if an error occurs then it is rolled back
    /** @par Example:
        @code{.py}
int ucnt = table.updateDpqlCommit({"counter": "@counter + 1"}, '@status == "active"');
        @endcode

        @param set hash of target column names to DPQL field expression strings
        @param cond DPQL search expression for the where clause
        @param sql an optional reference to a string to return the generated SQL
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return the count of rows updated

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw UPDATE-ERROR the set hash is empty or invalid
        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports
        @throw WHERE-ERROR unknown operator or invalid arguments generated for the where clause
        @throw COLUMN-ERROR invalid column reference

        @see updateDpql()

        @since %SqlUtil 3.0.0
    */
    int updateDpqlCommit(hash<string, string> set, string cond, reference<string> sql, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(parseDpqlUpdateSet(set), parseDpqlSearchExpression(cond), \sql, opt);
    }

    #! A @ref SqlUtil::AbstractTable::updateDpqlCommit() variant
    int updateDpqlCommit(hash<string, string> set, string cond, reference<string> sql) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(parseDpqlUpdateSet(set), parseDpqlSearchExpression(cond), \sql);
    }

    #! A @ref SqlUtil::AbstractTable::updateDpqlCommit() variant
    int updateDpqlCommit(hash<string, string> set, string cond, hash<auto> opt) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(parseDpqlUpdateSet(set), parseDpqlSearchExpression(cond), NOTHING, opt);
    }

    #! A @ref SqlUtil::AbstractTable::updateDpqlCommit() variant
    int updateDpqlCommit(hash<string, string> set, string cond) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(parseDpqlUpdateSet(set), parseDpqlSearchExpression(cond));
    }

    #! A @ref SqlUtil::AbstractTable::updateDpqlCommit() variant that updates all rows
    int updateDpqlCommit(hash<string, string> set) {
        on_success ds.commit();
        on_error ds.rollback();
        return updateIntern(parseDpqlUpdateSet(set));
    }

    #! updates rows in the table using DPQL assignment expressions and a DPQL search expression; no transaction management is performed with this method
    /** @par Example:
        @code{.py}
int ucnt = table.updateDpql({"counter": "@counter + 1"}, '@status == "active"');
        @endcode

        @param set hash of target column names to DPQL field expression strings
        @param cond DPQL search expression for the where clause
        @param sql an optional reference to a string to return the generated SQL
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return the count of rows updated

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw UPDATE-ERROR the set hash is empty or invalid
        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports
        @throw WHERE-ERROR unknown operator or invalid arguments generated for the where clause
        @throw COLUMN-ERROR invalid column reference

        @see updateDpqlCommit()

        @since %SqlUtil 3.0.0
    */
    int updateDpql(hash<string, string> set, string cond, reference<string> sql, hash<auto> opt) {
        return updateIntern(parseDpqlUpdateSet(set), parseDpqlSearchExpression(cond), \sql, opt);
    }

    #! A @ref SqlUtil::AbstractTable::updateDpql() variant
    int updateDpql(hash<string, string> set, string cond, reference<string> sql) {
        return updateIntern(parseDpqlUpdateSet(set), parseDpqlSearchExpression(cond), \sql);
    }

    #! A @ref SqlUtil::AbstractTable::updateDpql() variant
    int updateDpql(hash<string, string> set, string cond, hash<auto> opt) {
        return updateIntern(parseDpqlUpdateSet(set), parseDpqlSearchExpression(cond), NOTHING, opt);
    }

    #! A @ref SqlUtil::AbstractTable::updateDpql() variant
    int updateDpql(hash<string, string> set, string cond) {
        return updateIntern(parseDpqlUpdateSet(set), parseDpqlSearchExpression(cond));
    }

    #! A @ref SqlUtil::AbstractTable::updateDpql() variant that updates all rows
    int updateDpql(hash<string, string> set) {
        return updateIntern(parseDpqlUpdateSet(set));
    }

    #! updates rows using DPQL assignment expressions and a DPQL search expression and returns execution info; no transaction management is performed with this method
    /** @param set hash of target column names to DPQL field expression strings
        @param cond DPQL search expression for the where clause
        @param opt optional SQL data operation callback options; see @ref AbstractTable::SqlDataCallbackOptions for more info

        @return an info hash where the \c result key is assigned to the count of rows updated

        @throw DPQL-PARSE-ERROR invalid DPQL syntax
        @throw UPDATE-ERROR the set hash is empty or invalid
        @throw OPTION-ERROR an unknown option, or the \c "returning" option, which only an insert supports
        @throw WHERE-ERROR unknown operator or invalid arguments generated for the where clause
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 3.0.0
    */
    hash<SqlResultInfo> updateDpqlWithInfo(hash<string, string> set, string cond, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = updateIntern(parseDpqlUpdateSet(set), parseDpqlSearchExpression(cond), \rv.sql, opt, \rv.args);
        return rv;
    }

    #! A @ref SqlUtil::AbstractTable::updateDpqlWithInfo() variant that updates all rows
    hash<SqlResultInfo> updateDpqlWithInfo(hash<string, string> set, *hash<auto> opt) {
        hash<SqlResultInfo> rv();
        rv.result = updateIntern(parseDpqlUpdateSet(set), NOTHING, \rv.sql, opt, \rv.args);
        return rv;
    }

    #! Returns the SQL for the given update parameters
    /** @param set the hash of values to set, key values are column names, hash values are the values to assign to
        those columns, field references (@ref DataProvider::DataProviderFieldReference), data provider expressions
        (@ref DataProvider::DataProviderExpressionInfo), or update operators (see @ref sql_uop_funcs)

        @param cond the update condition

        @return a hash with the following keys:
        - \c sql: the SQL for the given update parameters
        - \c args: the arguments for the SQL statement

        @throw UPDATE-ERROR set hash is empty; invalid operators or update expressions; a value is a list for a column
        that takes no array
        @throw COLUMN-ERROR invalid column reference

        @since %SqlUtil 1.6
    */
    hash<SqlCommandInfo> getUpdateSql(hash<auto> set, *hash<auto> cond) {
        if (!set) {
            throw "UPDATE-ERROR", sprintf("%s: the set hash is empty", getDesc());
        }

        prepareCatalogName();
        # make query
        string sql = sprintf("update %s set ", getSqlName());

        hash<QueryInfo> qinfo = <QueryInfo>{
            "table": self,
            "args": (),

            "query_hash": {},
            "pseudo_column_map": {} + getPseudoColumnHash(),
            "expression_map": getExpressionMap(),

            # backwards-compatibility
            "where_operator_map": getWhereOperatorMap(),
            "column_operator_map": getColumnOperatorMap(),
        };

        # the values as they are bound, in the order of the columns
        list<auto> bind_values = getRowBindArgs(set);
        int pos = -1;

        list<string> sl = ();
        HashIterator i(set);
        while (i.next()) {
            ++pos;
            string key = i.getKey();
            auto value = i.getValue();
            string exp = sprintf("%s = ", getColumnSqlName(key));
            if (value instanceof hash<DataProviderFieldReference>) {
                exp += getColumnNameIntern(\qinfo, value.field);
            } else if (value instanceof hash<DataProviderExpression>) {
                exp += getExpressionIntern(\qinfo, ER_Field, value, getColumnDataType(key));
            } else if (value.typeCode() == NT_HASH && value.hasKey("cop")) {
                # issue #2962: a column operator gave INVALID-MEMBER for the missing "uop" key
                throw "UPDATE-ERROR", sprintf("%s: column %y: column operators (%s given) are not supported in the "
                    "set clause of an update; use an update operator (see the uop_*() functions, ex: "
                    "uop_plus(5) for <col> = <col> + 5), a field reference or an expression instead", getDesc(),
                    key, DataProvider::AbstractDataProvider::getErrorValue(value.cop));
            } else if (value instanceof hash<OperatorInfo>) {
                throw "UPDATE-ERROR", sprintf("%s: column %y: where operators (%s given) are not supported in the set "
                    "clause of an update; use an update operator (see the uop_*() functions)", getDesc(), key,
                    DataProvider::AbstractDataProvider::getErrorValue(value.op));
            } else if (value.typeCode() == NT_HASH && value.hasKey("uop") && value.uop) {
                exp += getUpdateExpression(getColumnSqlName(key), cast<hash<UpdateOperatorInfo>>(value));
            } else {
                exp += getColumnValuePlaceholder(key);
                if (value instanceof list<auto>) {
                    qinfo.list_context = <ListValueContext>{"table": self, "op": ListAssignmentOp, "column": key,
                        "exact_name": True};
                    push qinfo.args, getRowBindArgs({key: sqlutil_list_argument(qinfo, key, value, "UPDATE-ERROR")})[0];
                } else {
                    push qinfo.args, bind_values[pos];
                }
            }
            sl += exp;
        }

        sql += foldl $1 + ", " + $2, sl;

        if (cond) {
            sql += getWhereClauseIntern(\qinfo, cond);
        }

        return <SqlCommandInfo>{
            "sql": sql,
            "args": qinfo.args,
        };
    }

    #! A legacy @ref SqlUtil::AbstractTable::update() wrapper
    deprecated int updateNoCommit(hash<auto> set, *hash<auto> cond, *reference<string> sql) {
        return updateIntern(set, cond, \sql);
    }

    #! A legacy @ref SqlUtil::AbstractTable::update() wrapper
    deprecated int updateNoCommit(hash<auto> set, *hash<auto> cond, *hash<auto> opt) {
        return updateIntern(set, cond, NOTHING, opt);
    }

    private int updateIntern(hash<auto> set, *hash<auto> cond, *reference<string> sql, *hash<auto> opt,
            *reference<softlist<auto>> args) {
        validateDataOptionsIntern("update", \opt);
        hash<SqlCommandInfo> update_hash = getUpdateSql(set, cond);
        sql = update_hash.sql;
        args = update_hash.args;
        #printf("update_hash: %y\n", update_hash);
        return execData(opt, update_hash.sql, update_hash.args);
    }

    private string getUpdateExpression(string col, hash<UpdateOperatorInfo> uh) {
        hash um = getUpdateOperatorMap();

        # an operator that is not valid in its encoding is no operator: a UTF-16 one raised ENCODING-CONVERSION-ERROR
        # in the lookup (qore#9006)
        *hash cmd = DataProvider::AbstractDataProvider::isEncodingInvalid(uh.uop) ? NOTHING : um{uh.uop};
        if (!cmd)
            throw "UPDATE-ERROR", sprintf("%s: unknown update operator %s in %s: expecting one of: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorName(uh.uop),
                DataProvider::AbstractDataProvider::getErrorValue(uh), um.keys());

        if (cmd.arg) {
            string at = uh.arg.type();
            switch (cmd.arg) {
                default: {
                    if (at != cmd.arg)
                        throw "UPDATE-ERROR", sprintf("%s: invalid argument to update operator %y; got type %y, "
                            "expecting %y", getDesc(), uh.uop, at, cmd.arg);
                }
            }
        }

        if (cmd.sqlvalue)
            uh.arg = getSqlValue(uh.arg);
        else if (cmd.argcolumn) {
            if (!cmd.argoptional || uh.arg) {
                if (uh.arg.typeCode() != NT_STRING) {
                    throw "UPDATE-ERROR", sprintf("%s: expecting a string column designation for update operator %y; "
                        "got type %y instead", getDesc(), uh.uop, uh.arg.type());
                }
                hash<QueryInfo> empty_info();
                uh.arg = getColumnNameIntern(\empty_info, uh.arg);
            }
        } else if (cmd.columnargs) {
            if (uh.arg.typeCode() != NT_LIST) {
                throw "UPDATE-ERROR", sprintf("%s: expecting a list of column designators for update operator %y; "
                    "got type %y instead", getDesc(), uh.uop, uh.arg.type());
            }
            foreach auto narg in (\uh.arg) {
                switch (narg.typeCode()) {
                    case NT_STRING: {
                        hash<QueryInfo> empty_info();
                        narg = getColumnNameIntern(\empty_info, narg);
                        break;
                    }
                    case NT_HASH: {
                        hash<QueryInfo> info();
                        narg = doColumnOperatorIntern(\info, narg);
                        break;
                    }
                    default: throw "COLUMN-ERROR", sprintf("%s: expecting a string column designator or a update "
                        "operator hash; got %s in position %d/%d instead", getDesc(),
                        DataProvider::AbstractDataProvider::getErrorValue(narg), $#,
                        uh.arg.lsize());
                }
            }
        }

        string arg = (uh.nest ? getUpdateExpression(col, cast<hash<UpdateOperatorInfo>>(uh.nest)) : col);
        if (uh.nest && ((ArithmeticCops{uh.uop} && (ArithmeticCops{uh.nest.uop} || ConcatCops{uh.nest.uop}))
                || (ConcatCops{uh.uop} && ArithmeticCops{uh.nest.uop}))) {
            arg = sprintf("(%s)", arg);
        }

        return cmd.code(arg, uh.arg);
    }

    #! Returns @ref True "True" if the table has no data rows, @ref False "False" if not
    private bool emptyDataIntern() {
        list<auto> args;
        string sql = getSelectSql({"limit": 1}, \args);
        return !ds.vselectRow(sql, args);
    }

    private Columns checkUpsertRow(hash<auto> row, reference<int> upsert_strategy) {
        # the upsert closures keep the columns of the key: a copy of the key's column list, as clear() deletes the
        # key object of the table (issue #6686)
        return new Columns(getAllUpsertColumns(row).firstValue());
    }

    #! Returns a closure that inserts a row and updates the row with its upsert key if the insert is a duplicate
    /** A duplicate-row error on the insert does not say which unique key the row conflicts with: when it conflicts
        with a unique key other than the upsert key, no row has the upsert key, and the update matches no row.  The
        row is then inserted again without catching the error, so that the conflict raises the driver's exception,
        as with @ref UpsertUpdateFirst; the row is never dropped, and no other row is changed.
    */
    private code<int(hash<auto>)> getUpsertInsertFirst(Columns cols, hash<auto> example_row, *hash<auto> opt) {
        string insert_sql = getUpsertInsertSql(example_row);
        bool typed = hasTypedBinds();
        list updc = getUpsertUpdateColumns(example_row, cols, opt);
        # a row with only key columns (or with all other columns omitted from the update) has nothing to update
        *string update_sql = updc ? getUpsertUpdateSql(example_row, cols, \updc, opt) : NOTHING;
        *string key_sql = updc ? NOTHING : getUpsertKeySelectSql(cols, example_row);

        return int sub (hash<auto> row) {
            if (tryInsertImpl(insert_sql, row)) {
                return UR_Inserted;
            }

            if (key_sql) {
                # nothing to update: the existing row is unchanged (issue #6692)
                if (ds.vselectRow(key_sql, typed ? getRowBindArgs(row{cols.keys()}) : row{cols.keys()}.values())) {
                    return UR_Unchanged;
                }
            } else if (tryUpdate(update_sql, row, cols, updc, typed)) {
                return UR_Verified;
            }

            # the duplicate was on another unique key: raise it
            ds.vexec(insert_sql, typed ? getRowBindArgs(row) : row.values());
            return UR_Inserted;
        };
    }

    private code<int(hash<auto>)> getUpsertUpdateFirst(Columns cols, hash<auto> example_row, *hash<auto> opt) {
        string insert_sql = getUpsertInsertSql(example_row);
        bool typed = hasTypedBinds();
        list updc = getUpsertUpdateColumns(example_row, cols, opt);
        if (!updc) {
            # a row with only key columns, or with all other columns omitted from the update, has nothing to update:
            # an existing row is unchanged, and a new row is inserted (issue #6692)
            string key_sql = getUpsertKeySelectSql(cols, example_row);
            return int sub (hash<auto> row) {
                if (ds.vselectRow(key_sql, typed ? getRowBindArgs(row{cols.keys()}) : row{cols.keys()}.values())) {
                    return UR_Unchanged;
                }
                ds.vexec(insert_sql, typed ? getRowBindArgs(row) : row.values());
                return UR_Inserted;
            };
        }
        string update_sql = getUpsertUpdateSql(example_row, cols, \updc, opt);

        return int sub (hash<auto> row) {
            if (tryUpdate(update_sql, row, cols, updc, typed))
                return UR_Verified;

            ds.vexec(insert_sql, typed ? getRowBindArgs(row) : row.values());
            return UR_Inserted;
        };
    }

    private code<int(hash<auto>)> getUpsertSelectFirst(Columns cols, hash<auto> example_row, *hash<auto> opt,
            *hash<string, string> compare_sql) {
        #printf("getUpsertSelectFirst() %s: %y\n", name, cols.keys());
        list<string> updc();
        string select_sql = getUpsertSelectSql(example_row, cols, \updc, opt, compare_sql);
        string insert_sql = getUpsertInsertSql(example_row);
        bool typed = hasTypedBinds();
        # nothing to update: an existing row is unchanged (issue #6683)
        *string update_sql = updc ? getUpsertUpdateSql(example_row, cols, \updc, opt) : NOTHING;

        # the names of the columns in the row read, which a driver may give in another case than the table's
        # description (ex: MySQL) (issue #6674)
        *hash<string, string> dkeys;
        *hash<string, string> input_keys;
        if (compare_sql) {
            dkeys = map {$1: sprintf("stored%d", $#)}, updc;
            input_keys = map {$1: sprintf("input%d", $#)}, compare_sql.keys();
        }
        # CHAR values can come back padded. SQLite stores ordinary text even for a declared CHAR column.
        hash<string, bool> padded;
        bool sqlite = ds.getDriverName() == "sqlite3";
        bool oracle = ds.getDriverName() == "oracle";
        if (!sqlite) {
            foreach string key in (updc) {
                if (columns{key}.native_type =~ /^(?:n?char|character|bpchar)(?:\([0-9]+\))?$/i) {
                    padded{key} = True;
                }
            }
        }
        return int sub (hash<auto> row) {
            list<auto> args = typed ? getRowBindArgs(row{cols.keys()}) : row{cols.keys()}.values();
            if (compare_sql) {
                args = (typed ? getRowBindArgs(row{compare_sql.keys()}) : row{compare_sql.keys()}.values()) + args;
            }
            #printf("select_sql: %s args: %y\n", select_sql, args);
            *hash dbrow = ds.vselectRow(select_sql, args);
            if (!dbrow) {
                ds.vexec(insert_sql, typed ? getRowBindArgs(row) : row.values());
                return UR_Inserted;
            }
            if (!update_sql) {
                return UR_Unchanged;
            }
            if (!dkeys) {
                dkeys = getResultColumnKeys(dbrow, updc, "a select-first upsert");
            }
            # A driver may ask the same query to return converted input values alongside the stored columns.
            foreach string key in (updc) {
                auto input = input_keys{key} ? dbrow{input_keys{key}} : row{key};
                # NOTHING binds as SQL NULL. Oracle also stores empty text as NULL.
                if (!exists input || (oracle && input === "")) {
                    input = NULL;
                }
                if (!sameUpsertValue(dbrow{dkeys{key}}, input, padded{key} ?? False, sqlite)) {
                    tryUpdate(update_sql, row, cols, updc, typed);
                    return UR_Updated;
                }
            }
            return UR_Unchanged;
        };
    }

    # Drivers can return a different numeric type or scale for the same value. Keep value comparison for
    # these representations, but never let it coerce SQL NULL to zero, False or the empty string (#9802).
    private:internal static bool sameUpsertValue(auto stored, auto input, bool padded, bool sqlite) {
        if (stored === input) {
            return True;
        }
        if (stored === NULL || input === NULL) {
            return False;
        }
        # SQLite binds dates as timestamp text. A different or malformed value still needs an update.
        if (sqlite && input.typeCode() == NT_DATE && stored.typeCode() == NT_STRING) {
            try {
                return date(stored) === input;
            } catch (hash<ExceptionInfo> ex) {
                return False;
            }
        }
        if (padded && stored.typeCode() == NT_STRING && input.typeCode() == NT_STRING) {
            stored =~ s/ +\z//;
            input =~ s/ +\z//;
        }
        return stored == input;
    }

    #! Returns a closure that inserts a row unless a row with its upsert key exists
    /** A duplicate-row error on the insert does not say which unique key the row conflicts with: when no row has
        the upsert key, the row conflicts with another unique key, and it is inserted again without catching the
        error, so that the conflict raises the driver's exception instead of the row being dropped as unchanged.
    */
    private code<int(hash<auto>)> getUpsertInsertOnly(Columns cols, hash<auto> example_row, *hash<auto> opt) {
        string insert_sql = getUpsertInsertSql(example_row);
        bool typed = hasTypedBinds();
        string key_sql = getUpsertKeySelectSql(cols, example_row);

        return int sub (hash<auto> row) {
            if (tryInsertImpl(insert_sql, row)) {
                return UR_Inserted;
            }
            if (ds.vselectRow(key_sql, typed ? getRowBindArgs(row{cols.keys()}) : row{cols.keys()}.values())) {
                return UR_Unchanged;
            }

            # the duplicate was on another unique key: raise it
            ds.vexec(insert_sql, typed ? getRowBindArgs(row) : row.values());
            return UR_Inserted;
        };
    }

    #! returns the conditions of an upsert's SQL that compare the key columns with their bound values
    /** @param cols the key columns
        @param example_row a row of the input, whose value types select the conversion of the bound values

        @return the conditions joined with \c "and"; a key column whose values the database rounds or pads when it
        stores them (getDeleteOthersKeyCastTypes()) is compared with its bound value converted as the database stores
        it, so that the row of a key given in another form than it is stored in is found (issue #6676)
    */
    private string getUpsertKeyConditions(Columns cols, hash<auto> example_row) {
        return (map getColumnSqlName($1) + " = " + getUpsertValuePlaceholder(cols, example_row, $1), cols.keys())
            .join(" and ");
    }

    #! returns the placeholder of a value of an upsert: a value of a key column that the database rounds or pads when it stores it is converted as the database stores it (issue #6676)
    /** @param cols the key columns
        @param example_row a row of the input, whose value types select the conversion of the bound values
        @param col the column of the value

        @return \c "cast(%v as <type>)" for a key column with a type from getDeleteOthersKeyCastTypes(), otherwise
        \c "%v"; a driver's upsert that compares or selects key values in SQL of its own (ex: a \c MERGE statement)
        uses it for the key values, so that the row stored for a key is found
    */
    private string getUpsertValuePlaceholder(Columns cols, hash<auto> example_row, string col) {
        *string ct = getUpsertKeyCastType(cols, example_row, col);
        return ct ? getKeyCastExpr("%v", ct) : getKeyValuePlaceholder(col);
    }

    #! returns the type that an upsert converts the bound value of a key column to, or @ref nothing (issue #6676)
    private *string getUpsertKeyCastType(Columns cols, hash<auto> example_row, string col) {
        if (!cols.hasKey(col)) {
            return;
        }
        *string type = getUpsertKeyCastTypes(cols){col};
        return type ? getDeleteOthersKeyCastType(type, example_row{col}) : NOTHING;
    }

    #! returns the types of the key columns that upserts convert bound values to, read from the catalog once for each set of key columns and cached until clear() (issue #6676)
    private *hash<string, string> getUpsertKeyCastTypes(Columns cols) {
        list<string> kl = cols.keys();
        string ck = kl.join("\x01");
        # upsert() makes a closure for each row: the catalog is not read each time
        if (!upsert_key_casts.hasKey(ck)) {
            upsert_key_casts{ck} = getDeleteOthersKeyCastTypes(kl);
        }
        return upsert_key_casts{ck};
    }

    #! returns the conditions of the \c ON clause of a \c MERGE upsert that compare the key columns of the target \c t with the values of \c source (issue #6676)
    /** a value is converted as the column stores it for the comparison only, so that the value inserted is the value
        as bound, as with a plain insert
    */
    private string getUpsertMergeKeyConditions(Columns cols, hash<auto> example_row, string eq = " = ") {
        list<string> conds = ();
        foreach string col in (cols.keyIterator()) {
            string cn = getColumnSqlName(col);
            *string ct = getUpsertKeyCastType(cols, example_row, col);
            conds += sprintf("t.%s%s%s", cn, eq, ct ? getKeyCastExpr("source." + cn, ct) : "source." + cn);
        }
        return conds.join(" and ");
    }

    #! returns the signature of the conversions of the key values of a row by an upsert: rows with the same signature use the same SQL (issue #6676)
    private string getUpsertCastSignatureIntern(hash<string, string> casts, hash<auto> row) {
        return (map getDeleteOthersKeyCastType($1.value, row{$1.key}) ?? "-", casts.pairIterator()).join("\x01");
    }

    #! Returns SQL that selects the row with the upsert key given by the bind values of the key columns in order
    private string getUpsertKeySelectSql(Columns cols, hash<auto> example_row) {
        return sprintf("select %s from %s where %s",
            (foldl $1 + ", " + $2, getColumnSqlNames(cols.keys())),
            getSqlName(),
            getUpsertKeyConditions(cols, example_row));
    }

    private code<int(hash<auto>)> getUpsertUpdateOnly(Columns cols, hash<auto> example_row, *hash<auto> opt) {
        list updc = getUpsertUpdateColumns(example_row, cols, opt);
        if (!updc) {
            # nothing to update: a row is unchanged, and no row is inserted (issue #6692)
            return int sub (hash<auto> row) {
                return UR_Unchanged;
            };
        }
        string update_sql = getUpsertUpdateSql(example_row, cols, \updc, opt);
        bool typed = hasTypedBinds();

        return int sub (hash<auto> row) {
            return tryUpdate(update_sql, row, cols, updc, typed) ? UR_Verified : UR_Unchanged;
        };
    }

    private Columns getUpsertColumns(reference<string> csrc) {
        hash<string, Columns> rv = getAllUpsertColumns();
        csrc = rv.firstKey();
        return rv.firstValue();
    }

    #! Returns a hash with a single value
    /** @param row if given, a row to match a unique constraint or unique index

        @return a hash where the key is a description of the column set returned in the value;
        - if \a row is given, then this method returns a column set matching \a row
        - if \a row is not given, then this method returns the first unique constraint or unique index

        @throw UPSERT-ERROR either no unique constraint or index exists or none matching \a row exists
    */
    private hash<string, Columns> getAllUpsertColumns(*hash<auto> row) {
        if (!columns) {
            l.lock();
            on_exit l.unlock();
            getColumnsUnlocked();
        } else {
            prepareCatalogName();
        }
        if (!primaryKey) {
            getPrimaryKeyIntern();
        }

        if (!primaryKey.empty()) {
            if ((row && matchUniqueColumns(primaryKey, row)) || !row) {
                return {sprintf("primary key %s", primaryKey.getName()): primaryKey};
            }
        }

        # find unique constraints
        if (!constraints) {
            getConstraintsIntern();
        }
        foreach AbstractConstraint c in (constraints.iterator()) {
            if (c instanceof AbstractUniqueConstraint) {
                AbstractUniqueConstraint uc = cast<AbstractUniqueConstraint>(c);
                if ((row && matchUniqueColumns(uc, row)) || !row) {
                    return {sprintf("unique constraint %s", uc.getName()): uc};
                }
            }
        }

        # find unique indices
        if (!indexes) {
            getIndexesIntern();
        }
        foreach AbstractIndex ix in (indexes.iterator()) {
            if (ix.unique && ((row && matchUniqueColumns(ix.columns, row)) || !row)) {
                return {sprintf("unique index %s", ix.name): ix.columns};
            }
        }

        throw "UPSERT-ERROR", sprintf("%s: cannot perform upsert because there is no primary key, unique "
            "constraint, or unique index", getDesc());
    }

    private bool matchUniqueColumns(Columns cols, hash<auto> row) {
        if (row.size() < cols.size()) {
            return False;
        }
        # check if all keys described in the unique column set are used in the template row
        if (row{cols.keys()}.size() == cols.size()) {
            # now check the rest of the keys in the row to ensure that they are valid column names
            if (*hash<auto> invalid_columns = row - columns.keys()) {
                throw "COLUMN-ERROR", sprintf("%s upsert row references invalid columns: %s (valid columns: %y)",
                    getDesc(), DataProvider::AbstractDataProvider::getErrorNames(keys invalid_columns), columns.keys());
            }
            return True;
        }
        return False;
    }

    private string getUpsertSelectSql(hash<auto> row, Columns cols, reference<list<string>> updc,
            *hash<auto> opt, *hash<string, string> compare_sql) {
        if (cols.size() != row.size()) {
            # make list of columns not in unique key, without the columns that are not updated (issue #6683)
            *hash<string, bool> suh = map {$1: True}, opt.omit_update;
            map updc += $1, keys row, !cols.hasKey($1) && !suh{$1};
        }
        # a row with only key columns, or whose other columns are all omitted from the update, has nothing to compare
        # or update: the key columns are selected to find the row (issue #6683)
        list<auto> projections = getColumnSqlNames(updc ? updc : cols.keys());
        if (compare_sql) {
            # Positional aliases keep the additional columns distinct even when the table has names like "input0".
            projections = (map sprintf("%s as stored%d", $1, $#), projections)
                + (map sprintf("%s as input%d", $1, $#), compare_sql.values());
        }
        return sprintf("select %s from %s where %s", projections.join(", "), getSqlName(),
            getUpsertKeyConditions(cols, row));
    }

    private string getUpsertInsertSql(hash<auto> row) {
        string sql = sprintf("insert into %s (", getSqlName());
        sql += (foldl $1 + "," + $2, (map getColumnSqlName($1), keys row));
        sql += ") values (";
        sql += (foldl $1 + "," + $2, (map getColumnValuePlaceholder($1), keys row));
        sql += ")";
        return sql;
    }

    #! returns the columns of a row that an upsert updates: the columns that are not in the key nor omitted with the
    #! \c omit_update option
    private list<string> getUpsertUpdateColumns(hash<auto> row, Columns cols, *hash<auto> opt) {
        # hash of columns to skip on update if applicable
        *hash<string, bool> suh = map {$1: True}, opt.omit_update;
        return select keys row, !cols.hasKey($1) && !suh{$1};
    }

    private string getUpsertUpdateSql(hash<auto> row, Columns cols, reference updc, *hash<auto> opt) {
        # make list of columns not in unique key if necessary
        if (!updc) {
            updc = getUpsertUpdateColumns(row, cols, opt);
        }
        # an update without columns is not valid SQL: the callers handle a row with nothing to update (issue #6692)
        if (!updc) {
            throw "UPSERT-ERROR", sprintf("%s: the upsert has no column to update: %y", getDesc(), keys row);
        }

        # make sql
        prepareCatalogName();
        string sql = sprintf("update %s set ", getSqlName());
        sql += foldl $1 + ", " + $2, (map getColumnSqlName($1) + " = " + getColumnValuePlaceholder($1), updc);
        sql += " where ";
        sql += getUpsertKeyConditions(cols, row);

        return sql;
    }

    private softbool tryUpdate(string sql, hash<auto> row, Columns cols, list updc, bool typed = hasTypedBinds()) {
        # no column is in both lists
        list<auto> args = typed
            ? getRowBindArgs(row{updc} + row{cols.keys()})
            : row{updc}.values() + row{cols.keys()}.values();
        return ds.vexec(sql, args);
    }

    private checkValue(string cname, string argname, reference val, string type) {
        if (val === NULL) {
            delete val;
            return;
        }

        switch (type) {
            case Type::Int: {
                if (!val.intp())
                    throw "COLUMN-ERROR", sprintf("%s column %y: %s has type %y, expecting %y (value: %s)",
                        DataProvider::AbstractDataProvider::isEncodingInvalid(name)
                            ? DataProvider::AbstractDataProvider::getErrorName(name)
                            : name,
                        cname, argname, val.type(), type, DataProvider::AbstractDataProvider::getErrorValue(val));
                if (val.type() != type)
                    val = val.toInt();
                break;
            }
            case Type::Float: {
                if (!val.intp())
                    throw "COLUMN-ERROR", sprintf("%s column %y: %s has type %y, expecting %y (value: %s)",
                        getDesc(), cname, argname, val.type(), type,
                        DataProvider::AbstractDataProvider::getErrorValue(val));
                if (val.type() != type)
                    val = val.toFloat();
                break;
            }
            case Type::Number: {
                if (!val.intp())
                    throw "COLUMN-ERROR", sprintf("%s column %y: %s has type %y, expecting %y (value: %s)",
                        getDesc(), cname, argname, val.type(), type,
                        DataProvider::AbstractDataProvider::getErrorValue(val));
                if (val.type() != type)
                    val = number(val);
                break;
            }
            case Type::Boolean: {
                if (!val.intp())
                    throw "COLUMN-ERROR", sprintf("%s column %y: %s has type %y, expecting %y (value: %s)",
                        getDesc(), cname, argname, val.type(), type,
                        DataProvider::AbstractDataProvider::getErrorValue(val));
                if (val.type() != type)
                    val = val.toBool();
                break;
            }
            case Type::String: {
                if (!val.strp())
                    throw "COLUMN-ERROR", sprintf("%s column %y: %s has type %y, expecting %y (value: %s)",
                        getDesc(), cname, argname, val.type(), type,
                        DataProvider::AbstractDataProvider::getErrorValue(val));
                if (val.type() != type)
                    val = val.toString();
                break;
            }
            default: {
                if (val.type() != type)
                    throw "COLUMN-ERROR", sprintf("%s column %y: %s value for has type %y, expecting %y (value: "
                        "%s)", getDesc(), cname, argname, val.type(), type,
                        DataProvider::AbstractDataProvider::getErrorValue(val));
                break;
            }
        }
    }

    #! returns an SQL string corresponding to the list of commands in the argument
    /** @par Example:
        @code{.py}
string sql = t.getSqlFromList(list);
        @endcode

        @param l a list of SQL commands

        @return an SQL string corresponding to the list of commands in the argument
    */
    string getSqlFromList(list<auto> l) {
        return getCreateSqlImpl(l);
    }

    #! returns a string for use in SQL queries representing the DB-specific value of the argument
    /** @par Example:
        @code{.py}
string str = table.getSqlValue(date);
        @endcode

        @param v the value to convert to an SQL value

        @return a string representing the value usable in SQL strings for the given database driver

        @throw VALUE-ERROR the given value cannot be converted to an SQL string (missing rules for value)
        */
    string getSqlValue(auto v) {
        # no database has a literal for an object; its class can have a typeCode() or toString() method of its own, so
        # it is refused before any code asks it
        if (Qore::type(v) == Type::Object) {
            throw "VALUE-ERROR", sprintf("%s: class %s cannot convert an object of class %y to an SQL string",
                getDesc(), self.className(), get_class_name(v));
        }
        *string str = getSqlValueImpl(v);
        if (!exists str)
            throw "VALUE-ERROR", sprintf("%s: class %s cannot convert type %y to an SQL string (value: %s)",
                getDesc(), self.className(), v.type(), DataProvider::AbstractDataProvider::getErrorValue(v));

        return str;
    }

    #! returns the name of the table
    string getName() {
        return name;
    }

    #! reads in all attributes of the table from the database
    /** @par Example:
        @code{.py}
table.cache();
        @endcode

        @param opts cache options; see @ref SqlUtil::AbstractTable::CacheOptions for common options; each driver can support additional driver-specific options
    */
    cache(*hash<auto> opts) {
        l.lock();
        on_exit l.unlock();
        cacheUnlocked(opts);
    }

    #! purges the current table definition
    /** @par Example:
        @code{.py}
table.clear();
        @endcode
    */
    clear() {
        # the types of the key columns are read again (issue #6676)
        remove upsert_key_casts;
        l.lock();
        on_exit l.unlock();

        has_check_description = False;
        delete columns;
        delete primaryKey;
        delete foreignConstraints;
        delete constraints;
        delete indexes;
        delete triggers;
        delete partitionStrategy;
        delete partitions;
        partitionStrategyLoaded = False;
        partitionsLoaded = False;

        clearImpl();
    }

    #! returns @ref True "True" if this table supports table partitioning
    /** @since SqlUtil 3.0.0
    */
    bool supportsPartitions() {
        return supportsPartitionsImpl();
    }

    #! returns @ref True "True" if this table supports deferrable foreign constraints
    /** @par Example:
        @code{.py}
if (table.supportsDeferrableForeignConstraints()) {
    table.addForeignConstraint("fk_orders_accounts", "account_id", "accounts", "id",
        {"deferrable": True, "initially_deferred": True});
}
        @endcode

        @return @ref True "True" when the driver can create and introspect deferrable foreign constraints,
            @ref False "False" otherwise

        @since SqlUtil 3.0.0
    */
    bool supportsDeferrableForeignConstraints() {
        return supportsDeferrableForeignConstraintsImpl();
    }

    #! returns @ref True "True" if the driver supports the given portable partition method
    /** @param method \c "range", \c "list", or \c "hash"
        @param subpartition set to @ref True "True" to query support for the method below a parent partition

        @return @ref True "True" when the method has an equivalent driver implementation at the requested level

        @throw DBI-ERROR if the driver must query the server version and capability discovery fails

        @par Example:
        @code{.py}
if (table.supportsPartitionMethod("list")) {
    table.ensurePartition({"name": "orders_eu", "values": ("CZ", "DE", "FR")});
}
        @endcode

        @since SqlUtil 3.0.0
    */
    bool supportsPartitionMethod(string method, bool subpartition = False) {
        return supportsPartitions() && supportsPartitionMethodImpl(method.lwr(), subpartition);
    }

    #! returns @ref True "True" if selects can be restricted to one named physical partition
    /** @par Example:
        @code{.py}
if (table.supportsPartitionRead()) {
    *list<auto> archived_rows = table.selectRows({"partition": "events_2026_06"});
}
        @endcode

        @return @ref True "True" only when the driver implements the generic named-partition table qualifier

        @note PostgreSQL child-table reads and SQL Server partition-function predicates are not advertised as this
            capability because they do not have the same table-reference semantics.

        @since SqlUtil 3.0.0
    */
    bool supportsPartitionRead() {
        return supportsPartitions() && supportsPartitionReadImpl();
    }

    #! returns @ref True "True" if canonical partition names can be resolved without loading the full partition list
    /** @return @ref True "True" when getPartition() and name-bearing findPartitionBySpec() calls can use a
            targeted catalog query

        @note Bounds-only specifications can still require the complete catalog. A specification containing both
            canonical name and comparable bounds uses the targeted result when the bounds match.

        @since SqlUtil 3.0.0
    */
    bool supportsTargetedPartitionLookup() {
        return supportsPartitions() && supportsTargetedPartitionLookupImpl();
    }

    #! Returns whether bounded live partition catalog paging is available
    /** @return True for a live table whose driver implements listPartitionCatalogPage()
        @throw DBI-ERROR capability discovery failed
        @par Example
        Check this capability before inventorying a large retention allocation in bounded pages.
        @since SqlUtil 3.8.0
    */
    bool supportsPartitionCatalogPaging() {
        return !manual && supportsPartitions() && supportsPartitionCatalogPagingImpl();
    }

    #! Returns whether the driver can prove emptiness and drop one partition under the same database locks
    /** @return True when @ref dropEmptyPartition() is available
        @throw DBI-ERROR capability discovery failed
        @par Example
        Check this capability before scheduling physical removal of an empty retention partition.
        @note Callers must keep their retention policy, storage-generation fence and admission checks separately.
        @since SqlUtil 3.3.0
    */
    bool supportsEmptyPartitionDrop() {
        return supportsPartitions() && supportsEmptyPartitionDropImpl();
    }

    #! returns @ref True "True" if this table supports partition detach operations
    /** @since SqlUtil 3.0.0
    */
    bool supportsPartitionDetach() {
        return supportsPartitions() && supportsPartitionDetachImpl();
    }

    #! returns @ref True "True" if this table supports nontransactional concurrent partition detach
    /** @par Example:
        @code{.py}
if (table.supportsConcurrentPartitionDetach()) {
    AbstractTable archived = table.detachPartitionConcurrently("events_2026_06");
}
        @endcode

        @return @ref True "True" only when the driver and server version support the dedicated
            nontransactional concurrent-detach APIs

        @note This capability does not add a commit companion; the operation cannot run in a transaction block.

        @since SqlUtil 3.0.0
    */
    bool supportsConcurrentPartitionDetach() {
        return supportsPartitionDetach() && supportsConcurrentPartitionDetachImpl();
    }

    #! returns @ref True "True" if this table supports exchanging a partition with a standalone table
    /** @since SqlUtil 3.0.0
    */
    bool supportsPartitionExchange() {
        return supportsPartitions() && supportsPartitionExchangeImpl();
    }

    #! returns @ref True "True" if this table supports automatic partition materialization
    /** @since SqlUtil 3.0.0
    */
    bool supportsAutoPartitioning() {
        return supportsPartitions() && supportsAutoPartitioningImpl();
    }

    #! validates that another table has the same storage column shape
    /** The reusable storage shape consists of column names and order, native SQL types (including size, precision,
        scale, and driver-specific length semantics), and nullability.  Defaults and comments are excluded because
        they do not affect the physical compatibility of existing rows.  Individual database engines may enforce
        additional index, constraint, tablespace, or filegroup restrictions for specialized DDL operations.

        @param table the table to compare with this table

        @throw TABLE-SHAPE-ERROR the tables do not have identical storage column shapes

        @since SqlUtil 3.0.0
    */
    validateTableShape(AbstractTable table) {
        list<hash<auto>> source_shape = getTableStorageShape();
        list<hash<auto>> target_shape = table.getTableStorageShape();
        if (source_shape != target_shape) {
            throw "TABLE-SHAPE-ERROR", sprintf("%s and %s do not have identical storage column shapes; source: "
                "%y; target: %y", getDesc(), table.getDesc(), source_shape, target_shape);
        }
    }

    #! returns this table's partitioning strategy or @ref nothing if the table is not partitioned
    /** @since SqlUtil 3.0.0
    */
    *hash<PartitionStrategy> getPartitionStrategy() {
        bool lck = !l.lockOwner();
        if (lck) {
            l.lock();
        }
        on_exit if (lck) {
            l.unlock();
        }

        return getPartitionStrategyUnlocked();
    }

    #! returns partition descriptions keyed by canonical partition name
    /** @since SqlUtil 3.0.0
    */
    hash<string, PartitionInfo> listPartitions() {
        l.lock();
        on_exit l.unlock();

        return getPartitionsUnlocked();
    }

    #! Reads a bounded page of lightweight direct-child partition identities
    /** @param maximum_partitions maximum entries to return, from 1 through 1000
        @param cursor an unmodified next_cursor from this table's preceding page, or nothing to start
        @return entries and an opaque continuation; exhausted marks the final page
        @throw PARTITION-CATALOG-ERROR invalid page size, cursor, or parent identity
        @throw PARTITION-NOT-SUPPORTED offline table or unsupported driver
        @throw DBI-ERROR catalog query failed
        @par Example
        A retention planner can collect names in pages of 100, reject nested partitions, and only then
        inspect selected bounds with getPartition(). It must enforce its own total inventory budget.
        @note This reads fresh catalog metadata without filling the partition cache, inspecting bounds or
        sizes, recursing, or committing. A cursor is data, not a lock, snapshot, or authorization. Hold
        external DDL exclusion or a consistent database snapshot for a complete stable walk. Cursors must
        not be reused across databases or connections; the driver also checks the live parent identity.
        @since SqlUtil 3.8.0
    */
    hash<PartitionCatalogPage> listPartitionCatalogPage(int maximum_partitions, *hash<auto> cursor) {
        if (maximum_partitions < 1 || maximum_partitions > 1000) {
            throw "PARTITION-CATALOG-ERROR", "page size must be between 1 and 1000";
        }
        l.lock();
        on_exit l.unlock();
        if (!supportsPartitionCatalogPaging()) {
            throw "PARTITION-NOT-SUPPORTED", "bounded live partition catalog paging is not supported";
        }
        return listPartitionCatalogPageImpl(maximum_partitions, cursor);
    }

    #! returns one partition by canonical name without loading the complete catalog when supported
    /** @par Example:
        @code{.py}
*hash<PartitionInfo> june = table.getPartition("events_2026_06");
if (june) {
    printf("archive range: %y to %y\n", june.bound_from, june.bound_to);
}
        @endcode

        @param partition_name the canonical physical partition name

        @return the matching partition or @ref nothing when no partition with the given canonical name exists

        @throw PARTITION-NOT-SUPPORTED the database driver does not support table partitioning

        @note A targeted result is cached independently of the complete list. A later listPartitions() call still
            loads and returns the complete catalog.

        @note The \c ordinal field can be \c -1 when reproducing listPartitions() ordering would require loading the
            complete catalog; listPartitions() always returns normalized nonnegative ordinals.

        @since SqlUtil 3.0.0
    */
    *hash<PartitionInfo> getPartition(string partition_name) {
        l.lock();
        on_exit l.unlock();

        assertPartitionSupportUnlocked();
        return getPartitionByNameUnlocked(partition_name);
    }

    #! finds a partition matching the given specification
    /** @since SqlUtil 3.0.0
    */
    hash<PartitionLookupResult> findPartitionBySpec(hash<auto> spec) {
        l.lock();
        on_exit l.unlock();

        assertPartitionSupportUnlocked();
        return findPartitionBySpecImpl(normalizePartitionSpecUnlocked(spec, "PARTITION-ERROR"));
    }

    #! returns SQL to add a partition
    /** @param spec partition specification to add
        @param opt optional @ref PartitionCreationOptions "partition creation options"

        @note callbacks are invoked by this SQL generator; the partition cache is invalidated only when an executing
        SQL callback completes successfully

        @since SqlUtil 3.0.0
    */
    string getAddPartitionSql(hash<auto> spec, *hash<auto> opt) {
        # the method takes SQL text from the caller (the SQL bounds of a partition), which runs on the connection: code
        # restricted from database access calls it only on an object that it created, as for tryExecRaw(); the check is
        # in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        validateOptionsIntern("OPTION-ERROR", getAddPartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertPartitionSupportUnlocked();
        hash<PartitionSpec> ps = normalizePartitionSpecUnlocked(spec, "PARTITION-ERROR");
        validatePartitionCreationUnlocked(ps, "PARTITION-ERROR");
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getAddPartitionSqlImpl(ps, opt), AbstractDatabase::AC_Add,
            "partition", ps.name, name);
    }

    #! adds a partition without transaction management
    /** @param spec partition specification to add
        @param opt optional @ref PartitionCreationOptions "partition creation options"

        @note the executor invokes callbacks exactly once; it executes the SQL directly unless an executing SQL
        callback is configured

        @since SqlUtil 3.0.0
    */
    hash<PartitionInfo> addPartition(hash<auto> spec, *hash<auto> opt) {
        # the method takes SQL text from the caller (the SQL bounds of a partition), which runs on the connection: code
        # restricted from database access calls it only on an object that it created, as for tryExecRaw(); the check is
        # in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        validateOptionsIntern("OPTION-ERROR", getAddPartitionOptions(), \opt);

        string sql;
        hash<PartitionInfo> info;
        hash<PartitionSpec> ps;
        bool execute;

        {
            l.lock();
            on_exit l.unlock();

            assertPartitionSupportUnlocked();
            ps = normalizePartitionSpecUnlocked(spec, "PARTITION-ERROR");
            validatePartitionCreationUnlocked(ps, "PARTITION-ERROR");
            sql = getAddPartitionSqlImpl(ps, opt);
            info = makePartitionInfoUnlocked(ps);
            execute = partitionLifecycleExecutesUnlocked();
        }

        {
            on_error if (partitionSqlExecutedByCallback(opt)) {
                clearPartitionCache();
            }
            sql = AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Add, "partition", ps.name, name);
        }
        if (execute && !partitionSqlExecutedByCallback(opt)) {
            on_error clearPartitionCache();
            ds.execRaw(sql);
        }

        l.lock();
        on_exit l.unlock();
        if (!execute) {
            addPartitionToCacheUnlocked(ps);
            manual = True;
            return info;
        }

        clearPartitionsUnlocked();
        return resolveCreatedPartitionUnlocked(ps);
    }

    #! adds a partition and commits the transaction
    /** @since SqlUtil 3.0.0
    */
    hash<PartitionInfo> addPartitionCommit(hash<auto> spec, *hash<auto> opt) {
        # the method takes SQL text from the caller (the SQL bounds of a partition), which runs on the connection: code
        # restricted from database access calls it only on an object that it created, as for tryExecRaw(); the check is
        # in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        on_exit ds.commit();
        on_error ds.rollback();
        return addPartition(spec, opt);
    }

    #! returns SQL to drop a partition
    /** @since SqlUtil 3.0.0
    */
    string getDropPartitionSql(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropPartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertPartitionSupportUnlocked();
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getDropPartitionSqlImpl(partition_name, opt),
            AbstractDatabase::AC_Drop, "partition", partition_name, name);
    }

    #! returns SQL to drop a partition matching the given specification
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the SQL string required to drop the resolved partition

        @throw PARTITION-NOT-SUPPORTED the database driver does not support table partitioning
        @throw PARTITION-ERROR no matching partition exists or the specification cannot be resolved
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    string getDropPartitionSql(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropPartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertPartitionSupportUnlocked();
        string partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getDropPartitionSqlImpl(partition_name, opt),
            AbstractDatabase::AC_Drop, "partition", partition_name, name);
    }

    #! drops a partition without transaction management
    /** @since SqlUtil 3.0.0
    */
    dropPartition(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropPartitionOptions(), \opt);

        string sql;
        bool execute;

        {
            l.lock();
            on_exit l.unlock();

            assertPartitionSupportUnlocked();
            sql = getDropPartitionSqlImpl(partition_name, opt);
            execute = partitionLifecycleExecutesUnlocked();
        }

        {
            on_error if (partitionSqlExecutedByCallback(opt)) {
                clearPartitionCache();
            }
            sql = AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Drop, "partition", partition_name,
                name);
        }
        if (execute && !partitionSqlExecutedByCallback(opt)) {
            on_error clearPartitionCache();
            ds.execRaw(sql);
        }

        l.lock();
        on_exit l.unlock();
        if (!execute) {
            # the description is maintained locally; drop only the partition addressed by this call
            removePartitionFromCacheUnlocked(partition_name);
            manual = True;
            return;
        }
        clearPartitionsUnlocked();
    }

    #! drops a partition matching the given specification without transaction management
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @throw PARTITION-NOT-SUPPORTED the database driver does not support table partitioning
        @throw PARTITION-ERROR no matching partition exists or the specification cannot be resolved
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    dropPartition(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDropPartitionOptions(), \opt);

        string partition_name;

        {
            l.lock();
            on_exit l.unlock();

            assertPartitionSupportUnlocked();
            partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        }

        dropPartition(partition_name, opt);
    }

    #! drops a partition and commits the transaction
    /** @since SqlUtil 3.0.0
    */
    dropPartitionCommit(string partition_name, *hash<auto> opt) {
        on_exit ds.commit();
        on_error ds.rollback();
        dropPartition(partition_name, opt);
    }

    #! drops a partition matching the given specification and commits the transaction
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @throw PARTITION-NOT-SUPPORTED the database driver does not support table partitioning
        @throw PARTITION-ERROR no matching partition exists or the specification cannot be resolved
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    dropPartitionCommit(hash<auto> spec, *hash<auto> opt) {
        on_exit ds.commit();
        on_error ds.rollback();
        dropPartition(spec, opt);
    }

    #! Drops an unchanged physical partition only if it is empty while protected against concurrent writes
    /** @param expected the unmodified @ref PartitionInfo returned by @ref getPartition() or @ref listPartitions();
            the driver uses its physical identity and definition to reject stale discovery
        @param lock_timeout_ms positive per-lock wait bound, at most 60000 milliseconds
        @param statement_timeout_ms positive per-statement execution bound, at most 60000 milliseconds;
            must be at least the lock wait bound
        @return True if the empty partition was dropped, False if it still contains rows
        @throw PARTITION-NOT-SUPPORTED the driver cannot provide the atomic guarantee
        @throw PARTITION-ERROR the table is description-only, the transaction is not pinned, or the discovered
            partition identity, definition, isolation level or physical shape cannot be verified
        @throw OPTION-ERROR a timeout is outside the supported bounds
        @note Requires an active transaction on the calling thread. Success retains database locks until the
            caller commits or rolls back; after any error the caller must roll back. No CASCADE, backend
            termination, automatic failover retry or description-only simulation is performed. A lost result
            must be reconciled against the catalog and the caller's durable operation identity before retrying.
        @par Example
        A retention worker obtains a partition from the current catalog, checks its age and storage generation,
        and calls @ref dropEmptyPartitionCommit() to reclaim it without racing a late insert.
        @since SqlUtil 3.3.0
    */
    bool dropEmptyPartition(hash<PartitionInfo> expected, int lock_timeout_ms = 1000,
            int statement_timeout_ms = 5000) {
        if (lock_timeout_ms < 1 || statement_timeout_ms < lock_timeout_ms || statement_timeout_ms > 60000) {
            throw "OPTION-ERROR", "empty-partition drop requires 1 <= lock timeout <= statement timeout <= 60000 ms";
        }
        l.lock();
        on_exit l.unlock();
        if (manual || !ds.currentThreadInTransaction()) {
            throw "PARTITION-ERROR", "empty-partition drop requires a database table and a pinned transaction";
        }
        assertPartitionSupportUnlocked();
        if (!supportsEmptyPartitionDropImpl()) {
            throw "PARTITION-NOT-SUPPORTED", "the database driver does not support atomic empty-partition drop";
        }
        on_exit clearPartitionsUnlocked();
        return dropEmptyPartitionImpl(expected, lock_timeout_ms, statement_timeout_ms);
    }

    #! Drops an unchanged empty partition and completes the transaction
    /** @param expected catalog discovery record; see @ref dropEmptyPartition()
        @param lock_timeout_ms positive per-lock wait bound in milliseconds
        @param statement_timeout_ms positive per-statement execution bound in milliseconds
        @return True when dropped, False when nonempty
        @throw PARTITION-NOT-SUPPORTED the atomic operation is unavailable
        @throw PARTITION-ERROR the discovered partition or transaction cannot be verified
        @throw OPTION-ERROR invalid timeout bounds
        @note Like other Commit methods, this commits the current transaction on success and rolls it back on
            error. Use a dedicated maintenance transaction; unrelated work must be completed beforehand.
        @par Example
        @code{.py}
hash<PartitionInfo> partition = table.getPartition("events_2025_01");
ds.commit();
bool reclaimed = table.dropEmptyPartitionCommit(partition, 1000, 5000);
        @endcode
        @since SqlUtil 3.3.0
    */
    bool dropEmptyPartitionCommit(hash<PartitionInfo> expected, int lock_timeout_ms = 1000,
            int statement_timeout_ms = 5000) {
        on_error ds.rollback();
        on_success ds.commit();
        ds.beginTransaction();
        return dropEmptyPartition(expected, lock_timeout_ms, statement_timeout_ms);
    }

    #! returns SQL to truncate a partition
    /** @since SqlUtil 3.0.0
    */
    string getTruncatePartitionSql(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getTruncatePartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertPartitionSupportUnlocked();
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getTruncatePartitionSqlImpl(partition_name, opt),
            AbstractDatabase::AC_Truncate, "partition", partition_name, name);
    }

    #! returns SQL to truncate a partition matching the given specification
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the SQL string required to truncate the resolved partition

        @throw PARTITION-NOT-SUPPORTED the database driver does not support table partitioning
        @throw PARTITION-ERROR no matching partition exists or the specification cannot be resolved
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    string getTruncatePartitionSql(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getTruncatePartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertPartitionSupportUnlocked();
        string partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getTruncatePartitionSqlImpl(partition_name, opt),
            AbstractDatabase::AC_Truncate, "partition", partition_name, name);
    }

    #! truncates a partition without transaction management
    /** @since SqlUtil 3.0.0
    */
    truncatePartition(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getTruncatePartitionOptions(), \opt);

        string sql;
        {
            l.lock();
            on_exit l.unlock();

            assertPartitionSupportUnlocked();
            sql = getTruncatePartitionSqlImpl(partition_name, opt);
        }

        {
            on_error if (partitionSqlExecutedByCallback(opt)) {
                clearPartitionCache();
            }
            sql = AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Truncate, "partition",
                partition_name, name);
        }
        if (!partitionSqlExecutedByCallback(opt)) {
            on_error clearPartitionCache();
            ds.execRaw(sql);
        }
        clearPartitionCache();
    }

    #! truncates a partition matching the given specification without transaction management
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @throw PARTITION-NOT-SUPPORTED the database driver does not support table partitioning
        @throw PARTITION-ERROR no matching partition exists or the specification cannot be resolved
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    truncatePartition(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getTruncatePartitionOptions(), \opt);

        string partition_name;
        {
            l.lock();
            on_exit l.unlock();

            assertPartitionSupportUnlocked();
            partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        }

        truncatePartition(partition_name, opt);
    }

    #! truncates a partition and commits the transaction
    /** @since SqlUtil 3.0.0
    */
    truncatePartitionCommit(string partition_name, *hash<auto> opt) {
        on_exit ds.commit();
        on_error ds.rollback();
        truncatePartition(partition_name, opt);
    }

    #! truncates a partition matching the given specification and commits the transaction
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @throw PARTITION-NOT-SUPPORTED the database driver does not support table partitioning
        @throw PARTITION-ERROR no matching partition exists or the specification cannot be resolved
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    truncatePartitionCommit(hash<auto> spec, *hash<auto> opt) {
        on_exit ds.commit();
        on_error ds.rollback();
        truncatePartition(spec, opt);
    }

    #! returns SQL to detach a partition
    /** @since SqlUtil 3.0.0
    */
    string getDetachPartitionSql(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertPartitionDetachSupportUnlocked();
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getDetachPartitionSqlImpl(partition_name, opt),
            AbstractDatabase::AC_Modify, "partition", partition_name, name);
    }

    #! returns SQL to detach a partition matching the given specification
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the SQL string required to detach the resolved partition

        @throw PARTITION-NOT-SUPPORTED the database driver does not support detaching partitions
        @throw PARTITION-ERROR no matching partition exists or the specification cannot be resolved
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    string getDetachPartitionSql(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertPartitionDetachSupportUnlocked();
        string partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getDetachPartitionSqlImpl(partition_name, opt),
            AbstractDatabase::AC_Modify, "partition", partition_name, name);
    }

    #! detaches a partition without transaction management
    /** Detaches the named partition from this table, turning it into a standalone table with the same name and
        data, without dropping the data (PostgreSQL <tt>ALTER TABLE ... DETACH PARTITION</tt> semantics).

        @param partition_name the name of the partition to detach
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the detached relation as a standalone @ref AbstractTable object constructed against the same
        datasource; it is @b not added to any parent's @ref Tables cache, so the caller owns its lifecycle

        @throw PARTITION-NOT-SUPPORTED the database driver does not support detaching partitions

        @since SqlUtil 3.0.0
    */
    AbstractTable detachPartition(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        string sql;
        bool execute;
        string detached_name;

        {
            l.lock();
            on_exit l.unlock();

            assertPartitionDetachSupportUnlocked();
            # resolve the detached relation's name while the partition still belongs to this table
            detached_name = getDetachedTableNameImpl(partition_name);
            sql = getDetachPartitionSqlImpl(partition_name, opt);
            execute = partitionLifecycleExecutesUnlocked();
        }

        {
            on_error if (partitionSqlExecutedByCallback(opt)) {
                clearPartitionCache();
            }
            sql = AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Modify, "partition", partition_name,
                name);
        }
        if (execute && !partitionSqlExecutedByCallback(opt)) {
            on_error clearPartitionCache();
            ds.execRaw(sql);
        }

        {
            l.lock();
            on_exit l.unlock();
            if (execute) {
                clearPartitionsUnlocked();
            } else {
                # the description is maintained locally; detach only the partition addressed by this call
                removePartitionFromCacheUnlocked(partition_name);
                manual = True;
            }
        }

        # return the detached relation as a standalone table; not added to this table's cache
        # the table of the detached partition belongs to this object's owner (qore#8977)
        return AbstractTable::getTable(ds, detached_name, {"datasource_of": self});
    }

    #! detaches a partition matching the given specification without transaction management
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the detached relation as a standalone @ref AbstractTable object; see detachPartition()

        @throw PARTITION-NOT-SUPPORTED the database driver does not support detaching partitions
        @throw PARTITION-ERROR no matching partition exists or the specification cannot be resolved
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    AbstractTable detachPartition(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        string partition_name;

        {
            l.lock();
            on_exit l.unlock();

            assertPartitionDetachSupportUnlocked();
            partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        }

        return detachPartition(partition_name, opt);
    }

    #! detaches a partition and commits the transaction
    /** @return the detached relation as a standalone @ref AbstractTable object; see detachPartition()

        @throw PARTITION-NOT-SUPPORTED the database driver does not support detaching partitions

        @since SqlUtil 3.0.0
    */
    AbstractTable detachPartitionCommit(string partition_name, *hash<auto> opt) {
        on_exit ds.commit();
        on_error ds.rollback();
        return detachPartition(partition_name, opt);
    }

    #! detaches a partition matching the given specification and commits the transaction
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the detached relation as a standalone @ref AbstractTable object; see detachPartition()

        @throw PARTITION-NOT-SUPPORTED the database driver does not support detaching partitions
        @throw PARTITION-ERROR no matching partition exists or the specification cannot be resolved
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    AbstractTable detachPartitionCommit(hash<auto> spec, *hash<auto> opt) {
        on_exit ds.commit();
        on_error ds.rollback();
        return detachPartition(spec, opt);
    }

    #! returns SQL to detach a partition concurrently outside a transaction
    /** @par Example:
        @code{.py}
string sql = table.getDetachPartitionConcurrentlySql("events_2026_06");
        @endcode

        @param partition_name the canonical partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the nontransactional concurrent-detach SQL

        @throw PARTITION-NOT-SUPPORTED the database driver does not support concurrent detach
        @throw PARTITION-ERROR the partition does not exist, is already pending detach, or cannot be detached
            concurrently in the current table state
        @throw PARTITION-TRANSACTION-ERROR an executing callback is requested while the calling thread is in a
            transaction
        @throw OPTION-ERROR an invalid option is passed

        @note SQL generation alone does not execute the operation unless an executing SQL callback is configured.

        @since SqlUtil 3.0.0
    */
    string getDetachPartitionConcurrentlySql(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertConcurrentPartitionDetachSupportUnlocked();
        if (partitionSqlExecutedByCallback(opt)) {
            assertNontransactionalPartitionExecution();
        }
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getDetachPartitionConcurrentlySqlImpl(partition_name, opt),
            AbstractDatabase::AC_Modify, "partition", partition_name, name, NOTHING, "concurrent detach");
    }

    #! returns SQL to detach a partition matching a specification concurrently outside a transaction
    /** @par Example:
        @code{.py}
string sql = table.getDetachPartitionConcurrentlySql({"bound_from": 2026-06-01,
    "bound_to": 2026-07-01});
        @endcode

        @param spec a structurally valid partition specification resolving to exactly one existing partition
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the nontransactional concurrent-detach SQL

        @throw PARTITION-NOT-SUPPORTED the database driver does not support concurrent detach
        @throw PARTITION-ERROR the specification does not resolve uniquely or the partition cannot be detached
            concurrently in the current table state
        @throw PARTITION-TRANSACTION-ERROR an executing callback is requested while the calling thread is in a
            transaction
        @throw OPTION-ERROR an invalid option is passed

        @note SQL generation alone does not execute the operation unless an executing SQL callback is configured.

        @since SqlUtil 3.0.0
    */
    string getDetachPartitionConcurrentlySql(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertConcurrentPartitionDetachSupportUnlocked();
        string partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        if (partitionSqlExecutedByCallback(opt)) {
            assertNontransactionalPartitionExecution();
        }
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getDetachPartitionConcurrentlySqlImpl(partition_name, opt),
            AbstractDatabase::AC_Modify, "partition", partition_name, name, NOTHING, "concurrent detach");
    }

    #! detaches a partition concurrently using a dedicated autocommit connection
    /** @par Example:
        @code{.py}
AbstractTable archived = table.detachPartitionConcurrently("events_2026_06");
        @endcode

        This is deliberately a distinct nontransactional API with no commit companion.  It rejects a transaction
        held by the calling thread and executes on a fresh autocommit datasource cloned from this table's datasource
        configuration.  If the database operation is interrupted after marking the partition pending, call
        finalizePartitionDetach().

        @param partition_name the canonical partition name
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the detached standalone table

        @throw PARTITION-NOT-SUPPORTED the database driver does not support concurrent detach
        @throw PARTITION-ERROR the partition does not exist, is already pending detach, or cannot be detached
            concurrently in the current table state
        @throw PARTITION-TRANSACTION-ERROR the calling thread is in a transaction
        @throw OPTION-ERROR an invalid option is passed

        @note The caller datasource is not acquired for the DDL; direct execution uses a fresh autocommit datasource.

        @since SqlUtil 3.0.0
    */
    AbstractTable detachPartitionConcurrently(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);
        assertNontransactionalPartitionExecution();

        string detached_name;
        string sql;
        {
            l.lock();
            on_exit l.unlock();

            assertConcurrentPartitionDetachSupportUnlocked();
            detached_name = getDetachedTableNameImpl(partition_name);
            sql = getDetachPartitionConcurrentlySqlImpl(partition_name, opt);
        }

        {
            on_error clearPartitionCache();
            sql = AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Modify, "partition", partition_name,
                name, NOTHING, "concurrent detach");
            if (!partitionSqlExecutedByCallback(opt)) {
                execNontransactionalPartitionSql(sql);
            }
        }
        clearPartitionCache();
        # the table of the detached partition belongs to this object's owner (qore#8977)
        return AbstractTable::getTable(ds, detached_name, {"datasource_of": self});
    }

    #! detaches a partition matching a specification concurrently using a dedicated autocommit connection
    /** @par Example:
        @code{.py}
AbstractTable archived = table.detachPartitionConcurrently({"bound_from": 2026-06-01,
    "bound_to": 2026-07-01});
        @endcode

        @param spec a structurally valid partition specification resolving to exactly one existing partition
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the detached standalone table

        @throw PARTITION-NOT-SUPPORTED the database driver does not support concurrent detach
        @throw PARTITION-ERROR the specification does not resolve uniquely or the partition cannot be detached
            concurrently in the current table state
        @throw PARTITION-TRANSACTION-ERROR the calling thread is in a transaction
        @throw OPTION-ERROR an invalid option is passed

        @note This method has no commit companion and executes through the same nontransactional path as the
            name overload.

        @since SqlUtil 3.0.0
    */
    AbstractTable detachPartitionConcurrently(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        string partition_name;
        {
            l.lock();
            on_exit l.unlock();

            assertConcurrentPartitionDetachSupportUnlocked();
            partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        }
        return detachPartitionConcurrently(partition_name, opt);
    }

    #! returns SQL to finalize an interrupted concurrent partition detach
    /** @par Example:
        @code{.py}
string sql = table.getFinalizePartitionDetachSql("events_2026_06");
        @endcode

        @param partition_name the canonical name of a partition in the pending-detach state
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return SQL to finalize the pending concurrent detach

        @throw PARTITION-NOT-SUPPORTED the database driver does not support concurrent detach finalization
        @throw PARTITION-ERROR the partition does not exist or is not pending concurrent detach
        @throw PARTITION-TRANSACTION-ERROR an executing callback is requested while the calling thread is in a
            transaction
        @throw OPTION-ERROR an invalid option is passed

        @note This is explicit recovery SQL; SqlUtil never retries or polls for pending detach state.

        @since SqlUtil 3.0.0
    */
    string getFinalizePartitionDetachSql(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertConcurrentPartitionDetachSupportUnlocked();
        if (partitionSqlExecutedByCallback(opt)) {
            assertNontransactionalPartitionExecution();
        }
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getFinalizePartitionDetachSqlImpl(partition_name, opt),
            AbstractDatabase::AC_Modify, "partition", partition_name, name, NOTHING, "finalize concurrent detach");
    }

    #! returns SQL to finalize an interrupted concurrent detach matching a partition specification
    /** @par Example:
        @code{.py}
string sql = table.getFinalizePartitionDetachSql({"bound_from": 2026-06-01,
    "bound_to": 2026-07-01});
        @endcode

        @param spec a structurally valid specification resolving to one partition in the pending-detach state
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return SQL to finalize the pending concurrent detach

        @throw PARTITION-NOT-SUPPORTED the database driver does not support concurrent detach finalization
        @throw PARTITION-ERROR the specification does not resolve uniquely or the partition is not pending detach
        @throw PARTITION-TRANSACTION-ERROR an executing callback is requested while the calling thread is in a
            transaction
        @throw OPTION-ERROR an invalid option is passed

        @note This is explicit recovery SQL; SqlUtil never retries or polls for pending detach state.

        @since SqlUtil 3.0.0
    */
    string getFinalizePartitionDetachSql(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        l.lock();
        on_exit l.unlock();

        assertConcurrentPartitionDetachSupportUnlocked();
        string partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        if (partitionSqlExecutedByCallback(opt)) {
            assertNontransactionalPartitionExecution();
        }
        on_error if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        on_success if (partitionSqlExecutedByCallback(opt)) {
            clearPartitionsUnlocked();
        }
        return AbstractDatabase::doCallback(opt, getFinalizePartitionDetachSqlImpl(partition_name, opt),
            AbstractDatabase::AC_Modify, "partition", partition_name, name, NOTHING, "finalize concurrent detach");
    }

    #! finalizes an interrupted concurrent partition detach using a dedicated autocommit connection
    /** @par Example:
        @code{.py}
AbstractTable archived = table.finalizePartitionDetach("events_2026_06");
        @endcode

        @param partition_name the canonical name of a partition in the pending-detach state
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the detached standalone table

        @throw PARTITION-NOT-SUPPORTED the database driver does not support concurrent detach finalization
        @throw PARTITION-ERROR the partition does not exist or is not pending concurrent detach
        @throw PARTITION-TRANSACTION-ERROR the calling thread is in a transaction
        @throw OPTION-ERROR an invalid option is passed

        @note This method has no commit companion and executes on a fresh autocommit datasource.

        @since SqlUtil 3.0.0
    */
    AbstractTable finalizePartitionDetach(string partition_name, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);
        assertNontransactionalPartitionExecution();

        string detached_name;
        string sql;
        {
            l.lock();
            on_exit l.unlock();

            assertConcurrentPartitionDetachSupportUnlocked();
            detached_name = getDetachedTableNameImpl(partition_name);
            sql = getFinalizePartitionDetachSqlImpl(partition_name, opt);
        }

        {
            on_error clearPartitionCache();
            sql = AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Modify, "partition", partition_name,
                name, NOTHING, "finalize concurrent detach");
            if (!partitionSqlExecutedByCallback(opt)) {
                execNontransactionalPartitionSql(sql);
            }
        }
        clearPartitionCache();
        # the table of the detached partition belongs to this object's owner (qore#8977)
        return AbstractTable::getTable(ds, detached_name, {"datasource_of": self});
    }

    #! finalizes an interrupted concurrent detach matching a partition specification
    /** @par Example:
        @code{.py}
AbstractTable archived = table.finalizePartitionDetach({"bound_from": 2026-06-01,
    "bound_to": 2026-07-01});
        @endcode

        @param spec a structurally valid specification resolving to one partition in the pending-detach state
        @param opt optional @ref PartitionLifecycleOptions "partition lifecycle options"

        @return the detached standalone table

        @throw PARTITION-NOT-SUPPORTED the database driver does not support concurrent detach finalization
        @throw PARTITION-ERROR the specification does not resolve uniquely or the partition is not pending detach
        @throw PARTITION-TRANSACTION-ERROR the calling thread is in a transaction
        @throw OPTION-ERROR an invalid option is passed

        @note This method has no commit companion and executes through the same nontransactional path as the
            name overload.

        @since SqlUtil 3.0.0
    */
    AbstractTable finalizePartitionDetach(hash<auto> spec, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getDetachPartitionOptions(), \opt);

        string partition_name;
        {
            l.lock();
            on_exit l.unlock();

            assertConcurrentPartitionDetachSupportUnlocked();
            partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        }
        return finalizePartitionDetach(partition_name, opt);
    }

    #! returns SQL to exchange a partition with a standalone table
    /** The exchange target must use the exact same datasource object, must be nonpartitioned, and must pass
        validateTableShape().  Database-specific index, constraint, and storage placement requirements are checked
        by the driver or database engine.

        @param partition_name the canonical partition name
        @param exchange_table the standalone table whose data segment is exchanged with the partition
        @param opt optional @ref PartitionExchangeOptions "partition exchange options"

        @throw DATASOURCE-ERROR the exchange table uses a different datasource object
        @throw TABLE-ACCESS-DENIED the calling code may not use the exchange table in an operation of this table (see
        getSubtableFromObject())
        @throw PARTITION-NOT-SUPPORTED the database driver does not support partition exchange
        @throw PARTITION-ERROR the target is partitioned, incompatible, or the partition does not exist
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    string getExchangePartitionSql(string partition_name, AbstractTable exchange_table, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getExchangePartitionOptions(), \opt);
        validatePartitionExchangeTarget(exchange_table);

        l.lock();
        on_exit l.unlock();

        assertPartitionExchangeSupportUnlocked();
        string sql = getExchangePartitionSqlImpl(partition_name, exchange_table, opt);
        return AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Modify, "partition", partition_name,
            name, exchange_table.getName(), "exchange");
    }

    #! returns SQL to exchange a partition matching a specification with a standalone table
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param exchange_table the standalone table whose data segment is exchanged with the partition
        @param opt optional @ref PartitionExchangeOptions "partition exchange options"

        @throw DATASOURCE-ERROR the exchange table uses a different datasource object
        @throw TABLE-ACCESS-DENIED the calling code may not use the exchange table in an operation of this table (see
        getSubtableFromObject())
        @throw PARTITION-NOT-SUPPORTED the database driver does not support partition exchange
        @throw PARTITION-ERROR the target is partitioned, incompatible, or no matching partition exists
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    string getExchangePartitionSql(hash<auto> spec, AbstractTable exchange_table, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getExchangePartitionOptions(), \opt);
        validatePartitionExchangeTarget(exchange_table);

        l.lock();
        on_exit l.unlock();

        assertPartitionExchangeSupportUnlocked();
        string partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        string sql = getExchangePartitionSqlImpl(partition_name, exchange_table, opt);
        return AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Modify, "partition", partition_name,
            name, exchange_table.getName(), "exchange");
    }

    #! exchanges a partition with an empty standalone table without transaction management
    /** This operation moves the partition's rows into the empty standalone table without row-by-row data movement,
        leaving the partition empty.  Requiring an empty target gives Oracle exchange and SQL Server switch the same
        observable contract.

        @param partition_name the canonical partition name
        @param exchange_table the standalone table whose data segment is exchanged with the partition
        @param opt optional @ref PartitionExchangeOptions "partition exchange options"

        @throw DATASOURCE-ERROR the exchange table uses a different datasource object
        @throw TABLE-ACCESS-DENIED the calling code may not use the exchange table in an operation of this table (see
        getSubtableFromObject())
        @throw PARTITION-NOT-SUPPORTED the database driver does not support partition exchange
        @throw PARTITION-ERROR the target is partitioned, incompatible, or the partition does not exist
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    exchangePartition(string partition_name, AbstractTable exchange_table, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getExchangePartitionOptions(), \opt);
        validatePartitionExchangeTarget(exchange_table);

        string sql;
        {
            l.lock();
            on_exit l.unlock();

            assertPartitionExchangeSupportUnlocked();
            sql = getExchangePartitionSqlImpl(partition_name, exchange_table, opt);
        }

        sql = AbstractDatabase::doCallback(opt, sql, AbstractDatabase::AC_Modify, "partition", partition_name,
            name, exchange_table.getName(), "exchange");
        if (!partitionSqlExecutedByCallback(opt)) {
            ds.execRaw(sql);
        }
    }

    #! exchanges a partition matching a specification with a standalone table without transaction management
    /** @param spec a @ref SqlUtil::PartitionSpec "partition specification hash" used to resolve the current
            partition name
        @param exchange_table the standalone table whose data segment is exchanged with the partition
        @param opt optional @ref PartitionExchangeOptions "partition exchange options"

        @throw DATASOURCE-ERROR the exchange table uses a different datasource object
        @throw TABLE-ACCESS-DENIED the calling code may not use the exchange table in an operation of this table (see
        getSubtableFromObject())
        @throw PARTITION-NOT-SUPPORTED the database driver does not support partition exchange
        @throw PARTITION-ERROR the target is partitioned, incompatible, or no matching partition exists
        @throw OPTION-ERROR invalid or unsupported option

        @since SqlUtil 3.0.0
    */
    exchangePartition(hash<auto> spec, AbstractTable exchange_table, *hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", getExchangePartitionOptions(), \opt);
        # the policy of the caller for the exchange table before the partition is resolved (qore#8947), which queries
        # the database for a caller that may not use the exchange table otherwise; the string variant that is called
        # once it is resolved checks it again, deliberately, as it does for its own callers
        getSubtableFromObject(exchange_table);

        string partition_name;
        {
            l.lock();
            on_exit l.unlock();

            assertPartitionExchangeSupportUnlocked();
            partition_name = resolvePartitionNameForLifecycleSpecUnlocked(spec, "PARTITION-ERROR");
        }
        exchangePartition(partition_name, exchange_table, opt);
    }

    #! exchanges a partition with a standalone table and commits the transaction
    /** @since SqlUtil 3.0.0
    */
    exchangePartitionCommit(string partition_name, AbstractTable exchange_table, *hash<auto> opt) {
        on_exit ds.commit();
        on_error ds.rollback();
        exchangePartition(partition_name, exchange_table, opt);
    }

    #! exchanges a partition matching a specification with a standalone table and commits the transaction
    /** @since SqlUtil 3.0.0
    */
    exchangePartitionCommit(hash<auto> spec, AbstractTable exchange_table, *hash<auto> opt) {
        on_exit ds.commit();
        on_error ds.rollback();
        exchangePartition(spec, exchange_table, opt);
    }

    #! ensures that a partition matching the given specification exists
    /** @since SqlUtil 3.0.0
    */
    hash<PartitionEnsureResult> ensurePartition(hash<auto> spec, *hash<auto> opt) {
        # the method takes SQL text from the caller (the SQL bounds of a partition), which runs on the connection: code
        # restricted from database access calls it only on an object that it created, as for tryExecRaw(); the check is
        # in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        validateOptionsIntern("OPTION-ERROR", getAddPartitionOptions(), \opt);

        hash<PartitionSpec> ps;

        {
            l.lock();
            on_exit l.unlock();

            assertPartitionSupportUnlocked();
            ps = normalizePartitionSpecUnlocked(spec, "PARTITION-ERROR");

            *hash<PartitionEnsureResult> existing = resolveExistingPartitionUnlocked(ps);
            if (existing) {
                return existing;
            }

            if (supportsAutoPartitioningImpl() && partitionAutoStrategyCoversSpecImpl(ps)) {
                return makePartitionEnsureResult(False, False, True, PartitionVerifiedBy::Auto);
            }
        }

        # issue: handle the concurrent-create (TOCTOU) race deterministically: if the CREATE fails because the
        # partition already exists (another instance won the race), treat it as success by re-resolving the
        # partition by bounds and then by canonical name; any other failure propagates unchanged.  On drivers
        # where partition DDL is transactional (PostgreSQL), a failed statement aborts the transaction, so the
        # CREATE is wrapped in a savepoint that is rolled back before re-resolving; no retry loop or polling
        *AbstractSavepointHelper sp;
        if (inDb && partitionDdlIsTransactionalImpl()) {
            sp = getSavepointHelper();
        }

        hash<PartitionInfo> info;
        try {
            info = addPartition(ps, opt);
        } catch (hash<ExceptionInfo> ex) {
            # restore a usable transaction (and clear the savepoint so the helper's destructor does not act on it)
            if (sp) {
                sp.rollback();
                delete sp;
            }
            if (!isPartitionExistsErrorImpl(ex)) {
                rethrow;
            }
            l.lock();
            on_exit l.unlock();
            # the CREATE threw, so addPartition() never invalidated the cache; do it here before re-resolving
            clearPartitionsUnlocked();
            *hash<PartitionEnsureResult> raced = resolveExistingPartitionUnlocked(ps);
            if (raced) {
                return raced;
            }
            throw "PARTITION-ERROR", sprintf("%s: partition %y was reported as already existing but could not "
                "be resolved by bounds or by canonical name", getDesc(), ps.name);
        }
        # success: release the savepoint explicitly (the destructor would otherwise do it when sp goes out of scope)
        delete sp;
        return makePartitionEnsureResult(True, True, False,
            getPartitionVerificationMethod(ps, info), info);
    }

    #! resolves an already-existing partition for ensurePartition(), by typed bounds and then by canonical name
    /** @return the @ref PartitionEnsureResult for an existing partition, or @ref nothing if the partition does
        not yet exist (neither bounds nor canonical name resolve)

        @note the table lock must be held when calling this method

        @since SqlUtil 3.0.0
    */
    private *hash<PartitionEnsureResult> resolveExistingPartitionUnlocked(hash<PartitionSpec> ps) {
        hash<PartitionLookupResult> lookup = findPartitionBySpecImpl(ps);
        if (lookup.status == PartitionLookupStatus::Found) {
            return makePartitionEnsureResult(False, True, False,
                getPartitionVerificationMethod(ps, lookup.partition), lookup.partition);
        }

        if (lookup.status == PartitionLookupStatus::Uncomparable && ps.name) {
            *hash<PartitionInfo> info = getPartitionByNameUnlocked(ps.name);
            if (info) {
                return makePartitionEnsureResult(False, True, False, PartitionVerifiedBy::Name, info);
            }
        }

        return;
    }

    private string resolvePartitionNameForLifecycleSpecUnlocked(hash<auto> spec, string err) {
        hash<PartitionSpec> ps = normalizePartitionSpecUnlocked(spec, err);
        hash<PartitionLookupResult> lookup = findPartitionBySpecImpl(ps);
        if (lookup.status == PartitionLookupStatus::Found) {
            return lookup.partition.name;
        }

        if (lookup.status == PartitionLookupStatus::Uncomparable && ps.name) {
            *hash<PartitionInfo> info = getPartitionByNameUnlocked(ps.name);
            if (info) {
                return info.name;
            }
        }

        throw err, sprintf("%s: partition matching specification %s was not found%s", getDesc(),
            DataProvider::AbstractDataProvider::getErrorValue(spec),
            lookup.reason ? sprintf(": %s", lookup.reason) : "");
    }

    #! ensures that a partition matching the given specification exists and commits the transaction if it was created
    /** @since SqlUtil 3.0.0
    */
    hash<PartitionEnsureResult> ensurePartitionCommit(hash<auto> spec, *hash<auto> opt) {
        # the method takes SQL text from the caller (the SQL bounds of a partition), which runs on the connection: code
        # restricted from database access calls it only on an object that it created, as for tryExecRaw(); the check is
        # in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        on_exit ds.commit();
        on_error ds.rollback();
        return ensurePartition(spec, opt);
    }

    #! Returns a description hash of the table
    /** @return a description hash of the table

        @return currently this method does not return information for all supported elements; it returns only:
        - \c columns
        - \c primary_key
        - \c indexes
        - \c foreign_constraints

        @since %SqlUtil 1.7.5
    */
    hash<auto> getDescriptionHash(*hash<auto> opt) {
        validateOptionsIntern("OPTION-ERROR", GetDescriptionOptions, \opt);

        hash<auto> rv = {};

        l.lock();
        on_exit l.unlock();

        # cache the table if necessary
        if (!manual) {
            cacheUnlocked();
        }

        # driver-specific options are described under the key of the database's native driver, which a connection
        # through a generic driver (ex: jdbc) also applies
        string drv = getDriverOptionKeys()[0];

        # get column descriptions
        rv.columns = map {$1.key: $1.value.getDescriptionHash()}, columns.pairIterator();

        # issue #1483: the comment of the table
        *string table_comment_val = getCommentUnlocked();
        if (table_comment_val) {
            rv.comment = table_comment_val;
        }

        # add pk desc if available
        if (!primaryKey.empty()) {
            rv.primary_key = {
                "name": primaryKey.getName(),
                "columns": primaryKey.keys(),
            };
            *hash<auto> driver_opt = getPrimaryKeyDescriptionOptionsImpl(primaryKey);
            if (driver_opt) {
                rv.primary_key.driver{drv} = driver_opt;
            }
        }

        # add indexes
        if (indexes) {
            foreach hash<auto> i in (indexes.pairIterator()) {
                hash<auto> ix = {
                    "columns": i.value.columns.keys(),
                    "unique": i.value.unique ?? False,
                };
                *hash<auto> driver_opt = getIndexDescriptionOptionsImpl(i.value);
                if (driver_opt) {
                    ix.driver{drv} = driver_opt;
                }
                rv.indexes{i.key} = ix;
            }
        }
        if (has_check_description) {
            rv.check_constraints = {};
        }
        # add unique constraints
        if (constraints) {
            foreach AbstractConstraint c in (constraints.iterator()) {
                if (c instanceof AbstractCheckConstraint && supportsCheckDescriptionsImpl()) {
                    # An empty set opts back in when the catalog has only checks with special attributes.
                    if (!exists rv.check_constraints) {
                        rv.check_constraints = {};
                    }
                    AbstractCheckConstraint ck = cast<AbstractCheckConstraint>(c);
                    if (!ck.preserve_reason) {
                        rv.check_constraints{ck.getName()} = ck.getDescriptionExpression();
                    }
                    continue;
                }
                if (!(c instanceof AbstractUniqueConstraint)) {
                    continue;
                }
                AbstractUniqueConstraint uk = cast<AbstractUniqueConstraint>(c);
                hash<auto> desc;
                desc.columns = uk.keys();
                *hash<auto> driver_opt = getUniqueConstraintDescriptionOptionsImpl(uk);
                if (driver_opt) {
                    desc.driver = {drv: driver_opt};
                }
                rv.unique_constraints{uk.getName()} = desc;
            }
        }

        # add foreign constraints
        if (foreignConstraints) {
            foreach hash<auto> i in (foreignConstraints.pairIterator()) {
                hash<auto> fc = {
                    "table": i.value.target.table,
                    "columns": i.value.keys(),
                    "target_columns": i.value.target.columns.keys(),
                };
                if (i.value.deferrable) {
                    fc.deferrable = True;
                    fc.initially_deferred = i.value.initially_deferred;
                }
                # a referential action is kept so that a description read from the database and used as a template
                # keeps the action and does not drop and re-add the constraint on the next alignment
                if (i.value.on_delete) {
                    fc.on_delete = i.value.on_delete;
                }
                if (i.value.on_update) {
                    fc.on_update = i.value.on_update;
                }
                rv.foreign_constraints{i.key} = fc;
            }
        }

        *PartitionStrategy strategy = getPartitionStrategyUnlocked();
        if (strategy) {
            rv.partition_strategy = strategy;
        }

        if (opt.with_partitions) {
            hash<string, PartitionSpec> ph = getPartitionDescriptionHashUnlocked();
            if (ph) {
                rv.partitions = ph;
            }
        }

        return rv;
    }

    #! returns an object of class Columns describing the table
    /** @par Example:
        @code{.py}
Columns cols = table.describe();
        @endcode

        @return an object of class Columns describing the table; code whose sandbox refuses SQL text, other than library
        code, gets a copy, so that what it changes in it is not part of the description that the library writes the
        SQL of the table from (see @ref sqlutil_sandbox_subclasses); the same holds for the other methods that give
        description objects of the table, such as getIndexes(), getConstraints() and addColumn()
    */
    Columns describe() {
        # Option C (qore#9562): borrowers of a lent Table may read its description; callers whose sandbox refuses SQL
        # text get a deep copy (qore#9135)
        return getDescriptionForCaller(describeIntern());
    }

    #! returns @ref True if the table has a column of the given name
    /** @par Example:
        @code{.py}
bool has_id = table.hasColumn("id");
        @endcode

        @param name the name of the column

        @return @ref True if the table has a column of the given name

        @note Unlike describe(), the method gives no description object of the table, so any code that may use the
        table may call it (see @ref sqlutil_sandbox_connection_sql_text)

        @since %SqlUtil 3.12.0
    */
    bool hasColumn(string name) {
        return describeIntern().hasKey(name);
    }

    #! the description objects that a caller gets (qore#9135)
    /** Code whose sandbox refuses SQL text, other than library code, gets a copy of them: what it changes in them or
        adds to them (a column or an index that it creates with SQL text of its own) is never part of the description
        that the library writes the SQL of the table from (getUniqueConstraintIterator() gives an iterator over copies)
    */
    private:internal auto getDescriptionForCaller(auto v) {
        return exists v && callerGetsDescriptionCopy() ? AbstractTable::copyDescription(v) : v;
    }

    #! if the caller gets copies of the description objects (qore#9135)
    private:internal static bool callerGetsDescriptionCopy() {
        if (SandboxManager::isCallerRawSqlAllowed()) {
            return False;
        }
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        return !caller.library || caller.restricted;
    }

    #! a copy of a description object that shares no description object with it (qore#9135)
    /** The copy() methods of the description classes and their containers copy the description objects that they
        hold while the module marks the copy (sqlutil_description_copy()); the copies that other code makes keep
        sharing them, as before
    */
    private:internal static object copyDescription(object v) {
        return sqlutil_copy_description(v);
    }

    #! describe() for the drivers: without the check of the caller only when the immediate caller is library code
    /** The description objects are what the SQL of the table is written from: a subclass that the library did not
        declare gets them only as describe() gives them (qore#8977, qore#9135)

        @since %SqlUtil 3.12.0
    */
    private final Columns describeForLibrary() {
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        if (!caller.library || caller.restricted) {
            return getDescriptionForCaller(describeIntern());
        }
        return describeIntern();
    }

    #! describe() without the check of the caller, for the library's own use of the description (qore#8977)
    private:internal Columns describeIntern() {
        if (!columns) {
            l.lock();
            on_exit l.unlock();
            getColumnsUnlocked();
        } else {
            prepareCatalogName();
        }
        return columns;
    }

    #! returns an object of class AbstractPrimaryKey describing the primary key of the table
    /** If there is no primary key then the object returned will be empty (see @ref SqlUtil::AbstractPrimaryKey::empty())

        @par Example:
        @code{.py}
        @endcode

        @return an object of class AbstractPrimaryKey describing the primary key of the table
    */
    AbstractPrimaryKey getPrimaryKey() {
        return getDescriptionForCaller(getPrimaryKeyIntern());
    }

    #! getPrimaryKey() for the drivers: without the check of the caller only when the immediate caller is library code
    /** The description objects are what the SQL of the table is written from: a subclass that the library did not
        declare gets them only as getPrimaryKey() gives them (qore#8977, qore#9135)

        @since %SqlUtil 3.12.0
    */
    private final AbstractPrimaryKey getPrimaryKeyForLibrary() {
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        if (!caller.library || caller.restricted) {
            return getDescriptionForCaller(getPrimaryKeyIntern());
        }
        return getPrimaryKeyIntern();
    }

    #! getPrimaryKey() without the check of the caller, for the library's own use of the description (qore#8977)
    private:internal AbstractPrimaryKey getPrimaryKeyIntern() {
        if (!primaryKey) {
            l.lock();
            on_exit l.unlock();
            getPrimaryKeyUnlocked();
        }
        return primaryKey;
    }

    #! returns the given AbstractUniqueConstraint object if defined for the table (also includes the primary key)
    /** @par Example:
        @code{.py}
my *AbstractUniqueConstraint uk = table.findUniqueConstraint("uk_table2");
        @endcode

        @param name the name of the unique constraint to find

        @return the given AbstractUniqueConstraint object if defined for the table (also includes the primary key)
    */
    *AbstractUniqueConstraint findUniqueConstraint(string name) {
        return getDescriptionForCaller(findUniqueConstraintIntern(name));
    }

    #! findUniqueConstraint() without the check of the caller, for the library's own use of the description (qore#8977)
    private:internal *AbstractUniqueConstraint findUniqueConstraintIntern(string name) {
        if (!primaryKey) {
            getPrimaryKeyIntern();
        }
        if (!primaryKey.empty() && primaryKey.getName() == name) {
            return primaryKey;
        }
        if (!constraints) {
            getConstraintsIntern();
        }
        return constraints.hasKey(name) && constraints{name} instanceof AbstractUniqueConstraint
            ? constraints{name}
            : NOTHING;
    }

    #! returns the given AbstractUniqueConstraint object if defined for the table (also includes the primary key)
    /** @par Example:
        @code{.py}
my *AbstractUniqueConstraint uk = table.findUniqueConstraint("uk_table2");
        @endcode

        @param name the name of the unique constraint to find

        @return the given AbstractUniqueConstraint object if defined for the table (also includes the primary key)
    */
    private *AbstractUniqueConstraint findUniqueConstraintUnlocked(string name) {
        if (!primaryKey) {
            getPrimaryKeyUnlocked();
        }
        if (!primaryKey.empty() && primaryKey.getName() == name) {
            return primaryKey;
        }
        if (!constraints) {
            getConstraintsUnlocked();
        }
        return constraints.hasKey(name) && constraints{name} instanceof AbstractUniqueConstraint
            ? constraints{name}
            : NOTHING;
    }

    #! returns an object of class Indexes describing the indexes on the table
    /** If there are no indexes on the table then the object returned will be empty (see @ref SqlUtil::Indexes::empty())

        @par Example:
        @code{.py}
Indexes ix = table.getIndexes();
        @endcode

        @return an object of class Indexes describing the indexes on the table
    */
    Indexes getIndexes() {
        return getDescriptionForCaller(getIndexesIntern());
    }

    #! getIndexes() for the drivers: without the check of the caller only when the immediate caller is library code
    /** The description objects are what the SQL of the table is written from: a subclass that the library did not
        declare gets them only as getIndexes() gives them (qore#8977, qore#9135)

        @since %SqlUtil 3.12.0
    */
    private final Indexes getIndexesForLibrary() {
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        if (!caller.library || caller.restricted) {
            return getDescriptionForCaller(getIndexesIntern());
        }
        return getIndexesIntern();
    }

    #! getIndexes() without the check of the caller, for the library's own use of the description (qore#8977)
    private:internal Indexes getIndexesIntern() {
        if (!indexes) {
            l.lock();
            on_exit l.unlock();
            getIndexesUnlocked();
        }
        return indexes;
    }

    #! returns a ForeignConstraints object describing the foreign constraints that the table has on other tables
    /** @param opt options; a \c table_cache key gives a @ref SqlUtil::Tables "Tables" cache, which gets a table object
        for each target table that it does not have

        @throw TABLE-ACCESS-DENIED the calling code has no access of its own to the application's data (see
        @ref sqlutil_sandbox_table_names), it did not create this object with a datasource that it gave, a target
        table is not in the cache, and the code could not get it from its name (see getSubtableFromString()): such
        code gets no table object of another table of a connection that it does not own, also not in its cache
        @throw PERMISSION-DENIED the cache holds a target table on another datasource, which the calling code may not
        change (see @ref sqlutil_sandbox_object_changes; since %SqlUtil 3.11.0)
    */
    ForeignConstraints getForeignConstraints(*hash<auto> opt) {
        return getDescriptionForCaller(getForeignConstraintsIntern(opt));
    }

    #! Returns read-only catalog descriptions of the foreign constraints on this table
    /** Reads foreign constraint metadata from the database catalog without mutating or caching the table's
        schema-alignment descriptions (see @ref getForeignConstraints()).  The returned value is a plain data hash
        keyed by constraint name (or the synthetic key \c "sqlite_fk_<id>" on SQLite, where
        @ref SqlUtil::ForeignConstraintInfo::name is @ref nothing).

        See @ref SqlUtil::ForeignConstraintInfo for field semantics and driver-specific identifier case conventions.

        @par Example:
        @code{.py}
Table child(ds, "orders");
hash<string, hash<ForeignConstraintInfo>> fks = child.describeForeignConstraints();
foreach hash<auto> entry in (fks.pairIterator()) {
    hash<ForeignConstraintInfo> fk = entry.value;
    printf("%s -> %s.%s (key: %s, enforced: %y, validated: %y)\n",
        fk.name ?? entry.key, fk.target_owner ?? "-", fk.target_table ?? "-",
        fk.referenced_key ?? "-", fk.enforced, fk.validated);
    foreach hash<ForeignConstraintColumnPairInfo> pair in (fk.columns) {
        printf("  %s -> %s\n", pair.source_column, pair.target_column ?? "-");
    }
}
        @endcode

        @return a hash keyed by constraint key mapping to @ref SqlUtil::ForeignConstraintInfo

        @throw UNSUPPORTED-OPERATION the driver does not support foreign constraint catalog descriptions (for example,
        Sybase)

        @since SqlUtil 3.42
    */
    hash<string, hash<ForeignConstraintInfo>> describeForeignConstraints() {
        l.lock();
        on_exit l.unlock();
        return describeForeignConstraintsImpl();
    }

    #! getForeignConstraints() without the check of the caller, for the library's own use of the description (qore#8977)
    private:internal ForeignConstraints getForeignConstraintsIntern(*hash<auto> opt) {
        if (!foreignConstraints) {
            l.lock();
            on_exit l.unlock();
            getForeignConstraintsUnlocked(opt);
        }
        return foreignConstraints;
    }

    #! returns a Constraints object describing the non-foreign constraints on the table
    Constraints getConstraints() {
        return getDescriptionForCaller(getConstraintsIntern());
    }

    #! getConstraints() without the check of the caller, for the library's own use of the description (qore#8977)
    private:internal Constraints getConstraintsIntern() {
        if (!constraints) {
            l.lock();
            on_exit l.unlock();
            getConstraintsUnlocked();
        }
        return constraints;
    }

    #! returns an object of class Triggers describing the triggers on the table
    /** If there are no triggers on the table then the object returned will be empty (see @ref SqlUtil::Triggers::empty())

        @par Example:
        @code{.py}
Triggers trig = table.getTriggers();
        @endcode

        @return an object of class Triggers describing the triggers on the table
    */
    Triggers getTriggers() {
        return getDescriptionForCaller(getTriggersIntern());
    }

    #! getTriggers() for the drivers: without the check of the caller only when the immediate caller is library code
    /** The description objects are what the SQL of the table is written from: a subclass that the library did not
        declare gets them only as getTriggers() gives them (qore#8977, qore#9135)

        @since %SqlUtil 3.12.0
    */
    private final Triggers getTriggersForLibrary() {
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        if (!caller.library || caller.restricted) {
            return getDescriptionForCaller(getTriggersIntern());
        }
        return getTriggersIntern();
    }

    #! getTriggers() without the check of the caller, for the library's own use of the description (qore#8977)
    private:internal Triggers getTriggersIntern() {
        if (!triggers) {
            l.lock();
            on_exit l.unlock();
            getTriggersUnlocked();
        }
        return triggers;
    }

    #! returns an SQL string that could be used to rename the table in the database
    /** @par Example:
        @code{.py}
string sql = table.getRenameSql("new_name");
        @endcode

        @param new_name the new name for the table
        @param opt a hash of options for the SQL string; see @ref SqlUtil::AbstractTable::AlignTableOptions for
        common options; each driver can support additional driver-specific options

        @return an SQL string that could be used to rename the table in the database

        @throw OPTION-ERROR invalid or unsupported option passed

        @note If the @ref sql_callback_executed "sql_callback_executed option key" is @ref True "True",
        this method also renames the object internally (see @ref sql_callback_executed for more information),
        additionally if the \c "db_table_cache" option key is assigned to a @ref SqlUtil::Tables "Tables"
        argument, then the table cache is also updated with the name change in this case.

        @see
        - rename()
        - inDb() for a method that tells if the table is already in the database or not

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
        */
    string getRenameSql(string new_name, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getRenameSql", True);
        }
        validateOptionsIntern("OPTION-ERROR", getAlignTableOptions(), \opt);
        # the table cache of the option is changed as well: it is checked first, so that a refusal changes nothing
        if (opt.sql_callback_executed && opt.db_table_cache) {
            opt.db_table_cache.checkCallerMayRename(name);
        }

        l.lock();
        on_exit l.unlock();
        on_success if (opt.sql_callback_executed)
            doRenameIntern(new_name, opt.db_table_cache);

        return AbstractDatabase::doCallback(opt, getRenameSqlImpl(new_name), AbstractDatabase::AC_Rename, "table",
            name, NOTHING, new_name);
    }

    #! returns an SQL string that could be used to create the table and all known properties of the table
    /** @par Example:
        @code{.py}
printf("%s\n", table.getCreateSql());
        @endcode

        @param opt a hash of options for the SQL creation string

        @return an SQL string that could be used to create the table and all known properties of the table
    */
    string getCreateSqlString(*hash<auto> opt) {
        # other values are set in the options
        opt = AbstractTable::getAnyValueOptions(opt);
        # convert table alignment omission options to a hash and check
        if (opt.omit) opt.omit = getCheckOmissionOptions(opt.omit, "CREATE-TABLE-ERROR");

        l.lock();
        on_exit l.unlock();

        if (!manual)
            cacheUnlocked(opt);

        return getCreateSqlImpl(getCreateSqlUnlocked(opt));
    }

    #! returns a list of SQL strings that could be used to create the table and all known properties of the table
    /** @par Example:
        @code{.py}
map printf("$1;\n", $1), table.getCreateSql();
        @endcode

        @param opt a hash of options for the table, index, and constraint creation strings; see @ref TableCreationOptions for common options; each driver can support additional driver-specific options

        @return a list of SQL strings that could be used to create the table and all known properties of the table
    */
    list<auto> getCreateSql(*hash<auto> opt) {
        # other values are set in the options
        opt = AbstractTable::getAnyValueOptions(opt);
        # convert table alignment omission options to a hash and check
        if (opt.omit) opt.omit = getCheckOmissionOptions(opt.omit, "CREATE-TABLE-ERROR");

        l.lock();
        on_exit l.unlock();
        if (!manual)
            cacheUnlocked(opt);
        return getCreateSqlUnlocked(opt, False);
    }

    #! returns an SQL string that could be used to create the basic table structure without indexes and constraints
    /** @par Example:
        @code{.py}
string sql = table.getCreateTableSql();
        @endcode

        @param opt a hash of options for the table creation string; see @ref TableCreationOptions for common options; each driver can support additional driver-specific options

        @return an SQL string that could be used to create the basic table structure without indexes and constraints

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw CREATE-TABLE-ERROR an unknown omission given in the \c omit option
    */
    string getCreateTableSql(*hash<auto> opt) {
        # the options are validated as they are given, before the omission options are converted to a hash
        validateOptionsIntern("OPTION-ERROR", getTableCreationOptions(), \opt);

        # convert table alignment omission options to a hash and check
        if (opt.omit) opt.omit = getCheckOmissionOptions(opt.omit, "CREATE-TABLE-ERROR");
        l.lock();
        on_exit l.unlock();
        return getCreateTableSqlUnlocked(opt);
    }

    #! returns @ref True "True" if the table exists in the database, @ref False "False" if not
    /** this method will actively check the database if the table is defined there in case no configuration from the database has already been cached for the object

        @see AbstractTable::inDb()
    */
    bool checkExistence() {
        bool acquire = !l.lockOwner();
        if (acquire) {
            l.lock();
        }
        on_exit if (acquire) {
            l.unlock();
        }
        if (inDb) {
            prepareCatalogName();
            return True;
        }
        return checkExistenceImpl();
    }

    private *hash<string, bool> getCheckOmissionOptions(*softlist<softstring> ol, string err) {
        # convert table alignment omission options to a hash and check
        if (!ol)
            return;

        hash<string, bool> oh;
        foreach string ostr in (ol) {
            if (DataProvider::AbstractDataProvider::isEncodingInvalid(ostr) || !TableOmissionOptions{ostr})
                throw err, sprintf("omission option %s is unknown; known omission options: %y",
                    DataProvider::AbstractDataProvider::getErrorName(ostr), TableOmissionOptions.keys());
            oh{ostr} = True;
        }
        return oh;
    }

    private assertPartitionSupportUnlocked() {
        if (!supportsPartitionsImpl()) {
            throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support table partitioning", getDesc(),
                ds.getDriverName());
        }
    }

    private assertPartitionDetachSupportUnlocked() {
        assertPartitionSupportUnlocked();
        if (!supportsPartitionDetachImpl()) {
            throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support detaching partitions",
                getDesc(), ds.getDriverName());
        }
    }

    private assertConcurrentPartitionDetachSupportUnlocked() {
        assertPartitionDetachSupportUnlocked();
        if (!supportsConcurrentPartitionDetachImpl()) {
            throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support concurrent partition "
                "detach", getDesc(), ds.getDriverName());
        }
    }

    private assertPartitionExchangeSupportUnlocked() {
        assertPartitionSupportUnlocked();
        if (!supportsPartitionExchangeImpl()) {
            throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support exchanging partitions",
                getDesc(), ds.getDriverName());
        }
    }

    private setupPartitionStrategyUnlocked(hash<auto> strategy) {
        if (!supportsPartitionsImpl()) {
            throw "DESCRIPTION-ERROR", sprintf("%s: database driver %y does not support table partitioning",
                getDesc(), ds.getDriverName());
        }
        partitionStrategy = normalizePartitionStrategyUnlocked(strategy, "DESCRIPTION-ERROR");
        partitionStrategyLoaded = True;
    }

    private hash<PartitionStrategy> normalizePartitionStrategyUnlocked(hash<auto> strategy, string err) {
        return normalizePartitionStrategyLevelUnlocked(strategy, err, False);
    }

    private hash<PartitionStrategy> normalizePartitionStrategyLevelUnlocked(hash<auto> strategy, string err,
            bool subpartition) {
        strategy = {} + strategy;
        if (exists strategy.driver && strategy.driver.typeCode() != NT_HASH) {
            throw err, sprintf("%s: partition strategy key %y must be a hash; got %y", getDesc(), "driver",
                strategy.driver.type());
        }
        if (exists strategy.subpartition && strategy.subpartition.typeCode() != NT_HASH) {
            throw err, sprintf("%s: partition strategy key %y must be a hash; got %y", getDesc(), "subpartition",
                strategy.subpartition.type());
        }
        # the driver block and the automatic partition policy are written into the DDL as they are, and have no
        # structured form: code whose sandbox refuses SQL text gives neither (qore#9135)
        if ((exists strategy.driver || exists strategy.auto) && !SandboxManager::isCallerRawSqlAllowed()) {
            *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
            if (exists strategy.driver) {
                sqlutil_check_caller_sql_fragment(caller, "partition_driver", strategy.driver, NOTHING,
                    "the \"driver\" key of a partition strategy");
            }
            if (exists strategy.auto) {
                sqlutil_check_caller_sql_fragment(caller, "partition_auto", strategy.auto, NOTHING,
                    "the automatic partition policy (\"auto\") of a partition strategy");
            }
        }
        *hash<auto> driver = strategy.driver;
        *hash<auto> substrategy = strategy.subpartition;
        delete strategy.driver;
        delete strategy.subpartition;
        validateOptionsIntern(err, PartitionStrategyOptions, \strategy);
        if (driver) {
            strategy.driver = driver;
        }

        if (!strategy.method) {
            strategy.method = "range";
        }
        strategy.method = strategy.method.lwr();
        if (!inlist(strategy.method, ("range", "list", "hash"))) {
            throw err, sprintf("%s: unknown partition method %y; expected %y, %y, or %y", getDesc(),
                strategy.method, "range", "list", "hash");
        }
        if (!supportsPartitionMethodImpl(strategy.method, subpartition)) {
            throw err, sprintf("%s: database driver %y does not support portable %s partitioning%s", getDesc(),
                ds.getDriverName(), strategy.method, subpartition ? " below a parent partition" : "");
        }
        if (!strategy.columns) {
            throw err, sprintf("%s: partition strategy is missing the required %y key", getDesc(), "columns");
        }

        softlist<string> pcols = strategy.columns;
        if (!pcols) {
            throw err, sprintf("%s: partition strategy must reference at least one column", getDesc());
        }

        validatePartitionColumnsUnlocked(pcols, err);
        if (strategy.auto && strategy.method != "range") {
            throw err, sprintf("%s: automatic partition policy is only supported with range partitioning",
                getDesc());
        }
        if (substrategy) {
            strategy.subpartition = normalizePartitionStrategyLevelUnlocked(substrategy, err, True);
        }
        hash<PartitionStrategy> rv(strategy);
        return rv;
    }

    private validatePartitionColumnsUnlocked(softlist<string> pcols, string err) {
        if (!columns) {
            getColumnsUnlocked();
        }

        # a column name that is not valid in its encoding is no column; a UTF-16 one cannot be a key of the hash
        # (qore#9006)
        list<string> unknown = (select pcols, DataProvider::AbstractDataProvider::isEncodingInvalid($1));
        hash<string, bool> pch = map {$1: True}, pcols, !DataProvider::AbstractDataProvider::isEncodingInvalid($1);
        *hash<string, bool> invalid = pch - columns.keys();
        if (invalid) {
            unknown += invalid.keys();
        }
        if (unknown) {
            throw err, sprintf("%s: partition key references unknown column(s): %s; known columns: %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorNames(unknown), columns.keys());
        }
    }

    private validatePartitionUniqueKeysUnlocked(softlist<string> pcols, string err) {
        hash<string, bool> pch = map {$1: True}, pcols;

        if (!primaryKey.empty()) {
            *hash<string, bool> missing = pch - primaryKey.keys();
            if (missing) {
                throw err, sprintf("%s: primary key %y must include partition key column(s): %y", getDesc(),
                    primaryKey.getName(), missing.keys());
            }
        }

        foreach AbstractIndex ix in (indexes.iterator()) {
            if (!ix.unique) {
                continue;
            }
            *hash<string, bool> missing = pch - ix.columns.keys();
            if (missing) {
                throw err, sprintf("%s: unique index %y must include partition key column(s): %y", getDesc(),
                    ix.name, missing.keys());
            }
        }

        foreach AbstractConstraint c in (constraints.iterator()) {
            if (!(c instanceof AbstractUniqueConstraint)) {
                continue;
            }
            AbstractUniqueConstraint uk = cast<AbstractUniqueConstraint>(c);
            *hash<string, bool> missing = pch - uk.keys();
            if (missing) {
                throw err, sprintf("%s: unique constraint %y must include partition key column(s): %y", getDesc(),
                    uk.getName(), missing.keys());
            }
        }
    }

    #! validates and normalizes the portable partition-aligned index option
    /** A partition-aligned non-unique index need not include the partition key on every backend, but every
        supported backend requires an aligned unique key to contain all partition columns.  Keeping this invariant
        here gives callers deterministic validation before any driver DDL is generated.

        @since SqlUtil 3.0.0
    */
    private preparePartitionAlignedOptionsUnlocked(string err, string object_kind, string object_name, bool unique,
            hash<auto> object_columns, reference<hash<auto>> opt) {
        if (!opt.partition_aligned) {
            return;
        }

        *hash<PartitionStrategy> strategy = getPartitionStrategyUnlocked();
        if (!strategy) {
            throw err, sprintf("%s: partition-aligned %s %y requires a partitioned table", getDesc(), object_kind,
                object_name);
        }

        if (unique) {
            hash<string, bool> pch = map {$1: True}, getAllPartitionKeyColumnsUnlocked(strategy);
            *hash<string, bool> missing = pch - object_columns.keys();
            if (missing) {
                throw err, sprintf("%s: partition-aligned %s %y must include partition key column(s): %y",
                    getDesc(), object_kind, object_name, missing.keys());
            }
        }

        preparePartitionAlignedOptionsImpl(err, object_kind, object_name, unique, object_columns, \opt);
    }

    private softlist<string> getAllPartitionKeyColumnsUnlocked(hash<PartitionStrategy> strategy) {
        hash<string, bool> seen;
        list<string> rv = ();
        *hash<auto> current = strategy;
        while (current) {
            foreach string col in (current.columns) {
                if (!seen{col}) {
                    seen{col} = True;
                    rv += col;
                }
            }
            current = current.subpartition;
        }
        return rv;
    }

    private hash<PartitionSpec> normalizePartitionSpecUnlocked(hash<auto> spec, string err) {
        *PartitionStrategy strategy = getPartitionStrategyUnlocked();
        if (!strategy) {
            throw err, sprintf("%s: table has no partition strategy", getDesc());
        }
        return normalizePartitionSpecForStrategyUnlocked(spec, strategy, err);
    }

    private hash<PartitionSpec> normalizePartitionSpecForStrategyUnlocked(hash<auto> spec,
            hash<PartitionStrategy> strategy, string err) {
        hash<auto> ps = {} + spec;
        validateOptionsIntern(err, PartitionSpecOptions, \ps);

        # the SQL bounds of a partition, also from its driver block, which validateOptionsIntern() merged, are
        # written into the DDL as they are, and have no structured form (the typed bounds and values are): code whose
        # sandbox refuses SQL text gives none (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            *hash<ImmediateCallerInfo> caller;
            foreach string k in (PartitionSqlFragmentKeys) {
                if (exists ps{k}) {
                    caller = caller ?? SandboxManager::getImmediateCaller();
                    sqlutil_check_caller_sql_fragment(caller, "partition_bound", ps{k}, NOTHING,
                        sprintf("the %y key of partition %y", k, ps.name));
                }
            }
        }

        if (!ps.method) {
            ps.method = strategy.method;
        }
        if (ps.method != strategy.method) {
            throw err, sprintf("%s: partition method %s does not match table partition method %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorValue(ps.method), strategy.method);
        }

        if (!ps.columns) {
            ps.columns = strategy.columns;
        } else if (hasEncodingInvalidString(ps.columns) || ps.columns != strategy.columns) {
            # a column that is not valid in its encoding is no partition column: a UTF-16 one raised
            # ENCODING-CONVERSION-ERROR in the comparison (qore#9006)
            throw err, sprintf("%s: partition columns %s do not match table partition columns %y", getDesc(),
                DataProvider::AbstractDataProvider::getErrorValue(ps.columns), strategy.columns);
        }

        if (!exists ps.is_default) {
            ps.is_default = False;
        }

        bool has_typed_from = exists ps.bound_from;
        bool has_typed_to = exists ps.bound_to;
        bool has_sql_from = exists ps.bound_from_sql;
        bool has_sql_to = exists ps.bound_to_sql;
        bool has_bound_sql = exists ps.bound_sql;
        bool has_typed = has_typed_from || has_typed_to;
        bool has_sql_pair = has_sql_from || has_sql_to;
        bool has_values = exists ps.values;
        bool has_values_sql = exists ps.values_sql;
        bool has_modulus = exists ps.modulus;
        bool has_remainder = exists ps.remainder;

        switch (ps.method) {
            case "range": {
                if (has_values || has_values_sql || has_modulus || has_remainder) {
                    throw err, sprintf("%s: range partition %s cannot define list values or hash bucket fields",
                        getDesc(), getErrorNameValue(ps.name));
                }
                if (ps.is_default) {
                    if (has_typed || has_sql_pair || has_bound_sql) {
                        throw err, sprintf("%s: default range partition %s cannot have bounds", getDesc(),
                            getErrorNameValue(ps.name));
                    }
                    break;
                }
                if (has_bound_sql && (has_typed || has_sql_pair)) {
                    throw err, sprintf("%s: partition %s cannot combine %y with typed or paired SQL bounds",
                        getDesc(), getErrorNameValue(ps.name), "bound_sql");
                }
                if (has_typed && has_sql_pair) {
                    throw err, sprintf("%s: partition %s cannot combine typed bounds with SQL bounds", getDesc(),
                        getErrorNameValue(ps.name));
                }
                if (has_typed_from != has_typed_to) {
                    throw err, sprintf("%s: partition %s must define both %y and %y", getDesc(),
                        getErrorNameValue(ps.name), "bound_from", "bound_to");
                }
                if (has_sql_from != has_sql_to) {
                    throw err, sprintf("%s: partition %s must define both %y and %y", getDesc(),
                        getErrorNameValue(ps.name), "bound_from_sql", "bound_to_sql");
                }
                if (!has_bound_sql && !has_typed && !has_sql_pair) {
                    throw err, sprintf("%s: partition %s must define range bounds", getDesc(),
                        getErrorNameValue(ps.name));
                }
                if (has_typed) {
                    validatePartitionBoundCardinalityUnlocked(ps.bound_from, ps.columns, err, "bound_from");
                    validatePartitionBoundCardinalityUnlocked(ps.bound_to, ps.columns, err, "bound_to");
                    ps.bound_from = coercePartitionBoundUnlocked(ps.bound_from, ps.columns, err, "bound_from",
                        ps.name);
                    ps.bound_to = coercePartitionBoundUnlocked(ps.bound_to, ps.columns, err, "bound_to", ps.name);
                    validatePartitionTypedBoundsStructureUnlocked(ps, err);
                }
                break;
            }
            case "list": {
                if (has_typed || has_sql_pair || has_bound_sql || has_modulus || has_remainder) {
                    throw err, sprintf("%s: list partition %s cannot define range bounds or hash bucket fields",
                        getDesc(), getErrorNameValue(ps.name));
                }
                if (ps.is_default) {
                    if (has_values || has_values_sql) {
                        throw err, sprintf("%s: default list partition %s cannot define values", getDesc(),
                            getErrorNameValue(ps.name));
                    }
                    break;
                }
                if (has_values == has_values_sql) {
                    throw err, sprintf("%s: list partition %s must define exactly one of %y or %y", getDesc(),
                        getErrorNameValue(ps.name), "values", "values_sql");
                }
                if (has_values) {
                    if (!ps.values) {
                        throw err, sprintf("%s: list partition %s values cannot be empty", getDesc(),
                            getErrorNameValue(ps.name));
                    }
                    list<auto> values = ();
                    hash<string, bool> seen;
                    foreach auto value in (ps.values) {
                        validatePartitionBoundCardinalityUnlocked(value, ps.columns, err, "values");
                        value = coercePartitionBoundUnlocked(value, ps.columns, err, "values", ps.name);
                        string key = getPartitionValueKey(value);
                        if (seen{key}) {
                            throw err, sprintf("%s: list partition %s contains duplicate value %s", getDesc(),
                                getErrorNameValue(ps.name), DataProvider::AbstractDataProvider::getErrorValue(value));
                        }
                        seen{key} = True;
                        values += value;
                    }
                    ps.values = values;
                }
                break;
            }
            case "hash": {
                if (ps.is_default || has_typed || has_sql_pair || has_bound_sql || has_values || has_values_sql) {
                    throw err, sprintf("%s: hash partition %s can define only modulus and remainder bucket fields",
                        getDesc(), getErrorNameValue(ps.name));
                }
                if (!has_modulus || !has_remainder) {
                    throw err, sprintf("%s: hash partition %s requires both %y and %y", getDesc(),
                        getErrorNameValue(ps.name), "modulus", "remainder");
                }
                if (ps.modulus <= 0 || ps.remainder < 0 || ps.remainder >= ps.modulus) {
                    throw err, sprintf("%s: hash partition %s requires modulus > 0 and 0 <= remainder < modulus; "
                        "got modulus %d and remainder %d", getDesc(), getErrorNameValue(ps.name), ps.modulus,
                        ps.remainder);
                }
                break;
            }
        }

        if (ps.subpartitions) {
            if (!strategy.subpartition) {
                throw err, sprintf("%s: partition %s defines subpartitions but the table strategy does not",
                    getDesc(), getErrorNameValue(ps.name));
            }
            hash<PartitionStrategy> child_strategy(strategy.subpartition);
            hash<string, hash<auto>> subpartitions;
            foreach hash<auto> i in (ps.subpartitions.pairIterator()) {
                if (i.value.typeCode() != NT_HASH) {
                    throw err, sprintf("%s: subpartition %s of partition %s must be a hash; got %y", getDesc(),
                        DataProvider::AbstractDataProvider::getErrorName(i.key), getErrorNameValue(ps.name),
                        i.value.type());
                }
                hash<auto> child = {} + i.value;
                if (!child.name) {
                    child.name = i.key;
                } else if (child.name != i.key) {
                    throw err, sprintf("%s: subpartition key %s has mismatched name %s", getDesc(),
                        DataProvider::AbstractDataProvider::getErrorName(i.key), getErrorNameValue(child.name));
                }
                subpartitions{i.key} = normalizePartitionSpecForStrategyUnlocked(child, child_strategy, err);
            }
            validatePartitionSiblingDefinitionsUnlocked(subpartitions, err, ps.name);
            ps.subpartitions = subpartitions;
        }

        hash<PartitionSpec> rv(ps);
        return rv;
    }

    private validatePartitionBoundCardinalityUnlocked(auto value, softlist<string> pcols, string err, string key) {
        if (value.typeCode() == NT_LIST) {
            if (value.size() != pcols.size()) {
                throw err, sprintf("%s: partition %y has %d value(s) in %y but partition key has %d column(s): %y",
                    getDesc(), key, value.size(), key, pcols.size(), pcols);
            }
        } else if (pcols.size() != 1) {
            throw err, sprintf("%s: partition %y must be a list with %d value(s) for composite partition key %y",
                getDesc(), key, pcols.size(), pcols);
        }
    }

    #! Coerces a typed partition bound according to the effective driver-specific partition columns
    /** Only documented ISO date and datetime strings are converted, and only when the final AbstractColumn metadata
        identifies the corresponding partition column as a Qore date.  Other strings remain strings.
    */
    private auto coercePartitionBoundUnlocked(auto value, softlist<string> pcols, string err, string key,
            *string partition_name) {
        # the coercion is driven by the partition key's column metadata, so the columns must be loaded; a
        # specification passed to a lookup or lifecycle call on a table object that has not been loaded yet
        # would otherwise be coerced with no column metadata at all and could not match the catalog
        getColumnsUnlocked();

        if (value.typeCode() != NT_LIST) {
            return coercePartitionScalarBoundUnlocked(value, pcols[0], err, key, partition_name);
        }

        list<auto> rv();
        for (int i = 0; i < value.size(); ++i) {
            push rv, coercePartitionScalarBoundUnlocked(value[i], pcols[i], err, key, partition_name);
        }
        return rv;
    }

    #! Coerces one typed partition-bound value according to final column metadata
    private auto coercePartitionScalarBoundUnlocked(auto value, string column_name, string err, string key,
            *string partition_name) {
        # NOTE: partition keys can be driver expressions with no matching column, so the column metadata is
        # looked up without assuming that the key names a column
        *AbstractColumn col = columns.hasKey(column_name) ? columns{column_name} : NOTHING;

        if (value.typeCode() == NT_STRING && col.qore_type == Type::Date) {
            # Supported forms are YYYY-MM-DD and YYYY-MM-DD[T ]HH:mm:SS, with optional 1-6 digit fractional
            # seconds and optional Z or +/-HH:mm timezone on datetime values.
            if (value =~ /^\d{4}-\d{2}-\d{2}(?:[T ]\d{2}:\d{2}:\d{2}(?:\.\d{1,6})?(?:Z|[+-]\d{2}:\d{2})?)?$/) {
                try {
                    value = date(value);
                } catch (hash<ExceptionInfo> ex) {
                    throw err, sprintf("%s: partition %s %s value %y is not a valid ISO date or datetime for "
                        "column %y: %s", getDesc(), getErrorNameValue(partition_name), key, value, column_name,
                        ex.desc);
                }
            }
        }

        return canonicalizePartitionBoundValueImpl(value, col);
    }

    #! Returns the canonical representation of a typed partition-bound value for the given column
    /** Partition bounds are resolved by comparing the specification supplied by the caller against the bounds
        read back from the database catalog, so both sides must use the same representation for the same
        boundary.  Drivers override this method when a native column type cannot represent everything a Qore
        value can carry, and the database therefore stores a reduced value; for example a PostgreSQL \c date
        column holds a calendar day with no time of day, so a bound with a time component is stored as the day
        that contains it, and a specification that keeps the original time can never match the catalog.

        The default implementation returns the value unchanged.

        @param value the typed partition-bound value; never a list (composite bounds are canonicalized element by
        element, each with its own column)
        @param col the column metadata for the partition key element, if the partition key names a column

        @return the canonical value to store in the partition specification and to compare against catalog bounds

        @note the table lock is held when this method is called

        @since SqlUtil 3.2.0
    */
    private auto canonicalizePartitionBoundValueImpl(auto value, *AbstractColumn col) {
        return value;
    }

    private validatePartitionTypedBoundsStructureUnlocked(hash<auto> ps, string err) {
        if (!partitionBoundLess(ps.bound_from, ps.bound_to)) {
            throw err, sprintf("%s: partition %s lower bound must be less than upper bound", getDesc(),
                getErrorNameValue(ps.name));
        }
    }

    #! validates a structurally-normalized partition specification for creation
    /** This method is used only by table-creation and add-partition paths.  Lookup and lifecycle resolution use
        structural normalization without duplicate, overlap, or placement checks.

        @note the table lock must be held when calling this method

        @since SqlUtil 3.0.0
    */
    private validatePartitionCreationUnlocked(hash<PartitionSpec> ps, string err) {
        if (!ps.name) {
            throw err, sprintf("%s: partition name is required", getDesc());
        }

        hash<string, PartitionInfo> ph = getPartitionsUnlocked();
        # a name that is not valid in its encoding is the name of no partition: a UTF-16 one raised
        # ENCODING-CONVERSION-ERROR in the lookup (qore#9006)
        if (!DataProvider::AbstractDataProvider::isEncodingInvalid(ps.name) && ph.hasKey(ps.name)) {
            throw err, sprintf("%s: partition %y already exists", getDesc(), ps.name);
        }

        if (ps.is_default) {
            foreach hash<PartitionInfo> pi in (ph.iterator()) {
                if (pi.is_default) {
                    throw err, sprintf("%s: default partition %y already exists", getDesc(), pi.name);
                }
            }
        } else {
            switch (ps.method) {
                case "range": {
                    if (partitionSpecsHaveComparableBounds(ps)) {
                        foreach hash<PartitionInfo> pi in (ph.iterator()) {
                            # Prefer complete typed bounds even when diagnostic/native SQL bounds are also present.
                            if (pi.is_default || !exists pi.bound_from || !exists pi.bound_to) {
                                continue;
                            }
                            if (partitionBoundsOverlap(ps.bound_from, ps.bound_to, pi.bound_from, pi.bound_to)) {
                                throw err, sprintf("%s: partition %s bounds overlap existing partition %y",
                                    getDesc(), getErrorNameValue(ps.name), pi.name);
                            }
                        }
                    }
                    break;
                }
                case "list": {
                    if (ps.values) {
                        hash<string, string> existing_values;
                        foreach hash<PartitionInfo> pi in (ph.iterator()) {
                            if (pi.is_default || !pi.values) {
                                continue;
                            }
                            foreach auto value in (pi.values) {
                                existing_values{getPartitionValueKey(value)} = pi.name;
                            }
                        }
                        foreach auto value in (ps.values) {
                            string key = getPartitionValueKey(value);
                            if (existing_values.hasKey(key)) {
                                throw err, sprintf("%s: list partition %s value %s is already assigned to "
                                    "partition %y", getDesc(), getErrorNameValue(ps.name),
                                    DataProvider::AbstractDataProvider::getErrorValue(value),
                                    existing_values{key});
                            }
                        }
                    }
                    break;
                }
                case "hash": {
                    foreach hash<PartitionInfo> pi in (ph.iterator()) {
                        if (!exists pi.modulus || !exists pi.remainder) {
                            continue;
                        }
                        if (pi.modulus != ps.modulus) {
                            throw err, sprintf("%s: hash partition %s modulus %d does not match existing "
                                "partition %y modulus %d", getDesc(), getErrorNameValue(ps.name), ps.modulus, pi.name,
                                pi.modulus);
                        }
                        if (pi.remainder == ps.remainder) {
                            throw err, sprintf("%s: hash partition %s bucket %d/%d duplicates existing "
                                "partition %y", getDesc(), getErrorNameValue(ps.name), ps.remainder, ps.modulus,
                                pi.name);
                        }
                    }
                    break;
                }
            }
        }

        validatePartitionCreationImpl(ps, err);
    }

    private static bool partitionBoundLess(auto left, auto right) {
        if (left.typeCode() == NT_LIST && right.typeCode() == NT_LIST) {
            list<auto> ll = left;
            list<auto> rl = right;
            int size = min(ll.size(), rl.size());
            for (int i = 0; i < size; ++i) {
                if (ll[i] == rl[i]) {
                    continue;
                }
                return partitionBoundLess(ll[i], rl[i]);
            }
            return ll.size() < rl.size();
        }
        return left < right;
    }

    private static bool partitionBoundsOverlap(auto left_from, auto left_to, auto right_from, auto right_to) {
        return partitionBoundLess(left_from, right_to) && partitionBoundLess(right_from, left_to);
    }

    #! splits a driver-native comma-separated partition value list without splitting quoted strings or tuples
    private static list<string> splitPartitionSqlValues(string sql) {
        list<string> rv = ();
        int start = 0;
        int depth;
        bool quoted;
        int sql_len = sql.length();
        for (int i = 0; i < sql_len; ++i) {
            if (sql[i] == "'") {
                if (quoted && i + 1 < sql_len && sql[i + 1] == "'") {
                    ++i;
                } else {
                    quoted = !quoted;
                }
                continue;
            }
            if (quoted) {
                continue;
            }
            if (sql[i] == "(") {
                ++depth;
            } else if (sql[i] == ")") {
                --depth;
            } else if (sql[i] == "," && !depth) {
                rv += sql.substr(start, i - start);
                start = i + 1;
            }
        }
        rv += sql.substr(start);
        return rv;
    }

    private validatePartitionSiblingDefinitionsUnlocked(hash<string, hash<auto>> specs, string err,
            *string parent_name) {
        *string default_name;
        hash<string, string> list_value_owners;
        *int hash_modulus;
        hash<string, string> hash_remainder_owners;
        list<hash<PartitionSpec>> ranges = ();
        foreach hash<auto> raw in (specs.iterator()) {
            hash<PartitionSpec> spec(raw);
            if (!spec.name) {
                throw err, sprintf("%s: every subpartition of %s requires a name", getDesc(),
                    getErrorNameValue(parent_name));
            }
            if (spec.is_default) {
                if (default_name) {
                    throw err, sprintf("%s: subpartitions %s and %s of %s are both default partitions",
                        getDesc(), getErrorNameValue(spec.name), getErrorNameValue(default_name),
                        getErrorNameValue(parent_name));
                }
                default_name = spec.name;
                continue;
            }
            switch (spec.method) {
                case "range": {
                    if (partitionSpecsHaveComparableBounds(spec)) {
                        ranges += spec;
                    }
                    break;
                }
                case "list": {
                    foreach auto value in (spec.values) {
                        string key = getPartitionValueKey(value);
                        if (list_value_owners.hasKey(key)) {
                            throw err, sprintf("%s: list value %s is assigned to subpartitions %s and %s in "
                                "partition %s", getDesc(), DataProvider::AbstractDataProvider::getErrorValue(value),
                                getErrorNameValue(spec.name),
                                getErrorNameValue(list_value_owners{key}), getErrorNameValue(parent_name));
                        }
                        list_value_owners{key} = spec.name;
                    }
                    break;
                }
                case "hash": {
                    if (exists hash_modulus && spec.modulus != hash_modulus) {
                        throw err, sprintf("%s: hash subpartition %s in partition %s uses modulus %d instead of "
                            "%d", getDesc(), getErrorNameValue(spec.name), getErrorNameValue(parent_name), spec.modulus,
                            hash_modulus);
                    }
                    hash_modulus = spec.modulus;
                    string key = spec.remainder.toString();
                    if (hash_remainder_owners.hasKey(key)) {
                        throw err, sprintf("%s: hash subpartitions %s and %s in partition %s use duplicate "
                            "bucket %d/%d", getDesc(), getErrorNameValue(spec.name),
                            getErrorNameValue(hash_remainder_owners{key}), getErrorNameValue(parent_name),
                            spec.remainder, spec.modulus);
                    }
                    hash_remainder_owners{key} = spec.name;
                    break;
                }
            }
        }

        ranges = sort(ranges, int sub (hash<PartitionSpec> left, hash<PartitionSpec> right) {
            return partitionBoundLess(left.bound_from, right.bound_from) ? -1
                : (partitionBoundLess(right.bound_from, left.bound_from) ? 1 : 0);
        });
        for (int i = 1; i < ranges.size(); ++i) {
            if (partitionBoundsOverlap(ranges[i - 1].bound_from, ranges[i - 1].bound_to,
                ranges[i].bound_from, ranges[i].bound_to)) {
                throw err, sprintf("%s: subpartition %s bounds overlap sibling %s in partition %s", getDesc(),
                    getErrorNameValue(ranges[i].name), getErrorNameValue(ranges[i - 1].name),
                    getErrorNameValue(parent_name));
            }
        }
    }

    private static string getPartitionValueKey(auto value) {
        # a string that is not valid in its encoding cannot be written with "%y" (a UTF-16 one raises
        # ENCODING-CONVERSION-ERROR), so its key gives its encoding and its bytes, and a list that holds one the keys
        # of its elements (qore#9006)
        switch (value.typeCode()) {
            case NT_STRING:
                if (!value.isEncodingValid()) {
                    return sprintf("string:%s:%s", value.encoding(), binary(value).toHex());
                }
                break;
            case NT_LIST:
                if (hasEncodingInvalidString(value)) {
                    return sprintf("list:[%s]", (foldl $1 + "," + $2, (map getPartitionValueKey($1), value)));
                }
                break;
        }
        return sprintf("%y:%y", value.type(), value);
    }

    private hash<PartitionInfo> makePartitionInfoUnlocked(hash<PartitionSpec> ps) {
        if (!ps.name) {
            throw "PARTITION-ERROR", sprintf("%s: partition name is required", getDesc());
        }
        ensurePartitionsHashUnlocked();

        hash<PartitionInfo> info({
            "name": ps.name,
            "method": ps.method,
            "columns": ps.columns,
            "ordinal": partitions.size(),
            "is_default": ps.is_default,
        });

        if (exists ps.bound_from) info.bound_from = ps.bound_from;
        if (exists ps.bound_to) info.bound_to = ps.bound_to;
        if (exists ps.bound_from_sql) info.bound_from_sql = ps.bound_from_sql;
        if (exists ps.bound_to_sql) info.bound_to_sql = ps.bound_to_sql;
        if (exists ps.bound_sql) info.bound_sql = ps.bound_sql;
        if (exists ps.values) info.values = ps.values;
        if (exists ps.values_sql) info.values_sql = ps.values_sql;
        if (exists ps.modulus) info.modulus = ps.modulus;
        if (exists ps.remainder) info.remainder = ps.remainder;
        if (exists ps.subpartitions) info.subpartitions = ps.subpartitions;
        if (exists ps.schema) info.schema = ps.schema;
        if (exists ps.relation_name) info.relation_name = ps.relation_name;
        if (exists ps.sql_name) info.sql_name = ps.sql_name;
        if (exists ps.driver) info.driver = ps.driver;

        return info;
    }

    #! removes one partition from the cached table description without issuing any SQL
    /** Used when a lifecycle call is applied to a table object that maintains its description locally; the
        entire partition cache must not be discarded in that case, because for such an object the cache is the
        description itself, and clearing it dropped every other partition as well.

        @param partition_name the canonical name of the partition to remove from the description

        @note the table lock must be held when calling this method

        @since SqlUtil 3.2.0
    */
    private removePartitionFromCacheUnlocked(string partition_name) {
        ensurePartitionsHashUnlocked();
        remove partitions{partition_name};
        # keep the remaining descriptions contiguously ordered
        int ordinal = 0;
        foreach string pname in (keys partitions) {
            partitions{pname}.ordinal = ordinal++;
        }
        partitionsLoaded = True;
    }

    private hash<PartitionInfo> addPartitionToCacheUnlocked(hash<PartitionSpec> ps) {
        validatePartitionCreationUnlocked(ps, "PARTITION-ERROR");
        hash<PartitionInfo> info = makePartitionInfoUnlocked(ps);
        partitions{info.name} = info;
        partitionsLoaded = True;
        return info;
    }

    #! resolves and returns partition metadata after a successful live creation
    /** @note the table lock must be held and the partition cache must have been cleared before calling this method

        @since SqlUtil 3.0.0
    */
    private hash<PartitionInfo> resolveCreatedPartitionUnlocked(hash<PartitionSpec> ps) {
        hash<PartitionLookupResult> lookup = findPartitionBySpecImpl(ps);
        if (lookup.status == PartitionLookupStatus::Found) {
            return lookup.partition;
        }

        if (ps.name) {
            *hash<PartitionInfo> info = getPartitionByNameUnlocked(ps.name);
            if (info) {
                return info;
            }
        }

        throw "PARTITION-ERROR", sprintf("%s: partition %y was created but could not be re-resolved by bounds or "
            "canonical name", getDesc(), ps.name);
    }

    private hash<PartitionEnsureResult> makePartitionEnsureResult(bool created, bool materialized,
            bool deferred_auto, PartitionVerifiedBy verified_by, *hash<PartitionInfo> partition) {
        hash<PartitionEnsureResult> rv({
            "created": created,
            "materialized": materialized,
            "deferred_auto": deferred_auto,
            "verified_by": verified_by,
            "bounds_verified": verified_by == PartitionVerifiedBy::Bounds,
            "partition": partition,
        });
        return rv;
    }

    private *hash<PartitionStrategy> getPartitionStrategyUnlocked() {
        if (partitionStrategyLoaded) {
            return partitionStrategy;
        }
        if (manual || !supportsPartitionsImpl()) {
            partitionStrategyLoaded = True;
            return partitionStrategy;
        }

        partitionStrategy = getPartitionStrategyImpl();
        partitionStrategyLoaded = True;
        if (partitionStrategy) {
            inDb = True;
        }
        return partitionStrategy;
    }

    private hash<string, PartitionInfo> getPartitionsUnlocked() {
        ensurePartitionsHashUnlocked();
        if (partitionsLoaded) {
            return partitions;
        }
        if (manual || !supportsPartitionsImpl()) {
            partitionsLoaded = True;
            return partitions;
        }

        partitions = getPartitionsImpl();
        partitionsLoaded = True;
        if (partitions) {
            inDb = True;
        }
        return partitions;
    }

    #! returns one partition by canonical name using a targeted driver query when available
    /** @note the table lock must be held when calling this method

        @since SqlUtil 3.0.0
    */
    private *hash<PartitionInfo> getPartitionByNameUnlocked(string partition_name) {
        ensurePartitionsHashUnlocked();
        if (partitions.hasKey(partition_name)) {
            return partitions{partition_name};
        }

        if (!manual && supportsTargetedPartitionLookupImpl()) {
            *hash<PartitionInfo> info = getPartitionByNameImpl(partition_name);
            if (info) {
                partitions{info.name} = info;
                inDb = True;
            }
            return info;
        }

        hash<string, PartitionInfo> ph = getPartitionsUnlocked();
        return ph.hasKey(partition_name) ? ph{partition_name} : NOTHING;
    }

    #! returns the recreatable table-description representation of all physical partitions
    /** Runtime catalog metadata is deliberately excluded.  The enclosing hash key is the canonical partition
        name, so the returned PartitionSpec hashes do not repeat it.

        @note the table lock must be held when calling this method

        @since SqlUtil 3.0.0
    */
    private hash<string, PartitionSpec> getPartitionDescriptionHashUnlocked() {
        hash<string, PartitionSpec> rv();
        foreach hash<PartitionInfo> pi in (getPartitionsUnlocked().iterator()) {
            rv{pi.name} = getPartitionDescriptionUnlocked(pi);
        }
        return rv;
    }

    #! converts introspection-oriented partition information to a recreatable partition specification
    /** Typed bounds take precedence when both are available, followed by paired native SQL bounds and then a
        complete native bound expression.  Mutually-exclusive bound representations are never returned.

        @note the table lock must be held when calling this method

        @since SqlUtil 3.0.0
    */
    private hash<PartitionSpec> getPartitionDescriptionUnlocked(hash<PartitionInfo> pi) {
        hash<PartitionSpec> rv();
        if (pi.method != "range") {
            rv.method = pi.method;
        }

        if (pi.is_default) {
            rv.is_default = True;
        } else {
            switch (pi.method) {
                case "range": {
                    if (exists pi.bound_from && exists pi.bound_to) {
                        rv.bound_from = pi.bound_from;
                        rv.bound_to = pi.bound_to;
                    } else if (exists pi.bound_from_sql && exists pi.bound_to_sql) {
                        rv.bound_from_sql = pi.bound_from_sql;
                        rv.bound_to_sql = pi.bound_to_sql;
                    } else if (exists pi.bound_sql) {
                        rv.bound_sql = pi.bound_sql;
                    } else {
                        throw "PARTITION-ERROR", sprintf("%s: introspected range partition %y has no complete "
                            "recreatable bound representation: %y", getDesc(), pi.name, pi);
                    }
                    break;
                }
                case "list": {
                    if (pi.values) {
                        rv.values = pi.values;
                    } else if (pi.values_sql) {
                        rv.values_sql = pi.values_sql;
                    } else {
                        throw "PARTITION-ERROR", sprintf("%s: introspected list partition %y has no recreatable "
                            "value representation: %y", getDesc(), pi.name, pi);
                    }
                    break;
                }
                case "hash": {
                    if (!exists pi.modulus || !exists pi.remainder) {
                        throw "PARTITION-ERROR", sprintf("%s: introspected hash partition %y has no recreatable "
                            "bucket definition: %y", getDesc(), pi.name, pi);
                    }
                    rv.modulus = pi.modulus;
                    rv.remainder = pi.remainder;
                    break;
                }
            }
        }

        if (pi.subpartitions) {
            hash<string, hash<auto>> children;
            foreach hash<auto> child in (pi.subpartitions.iterator()) {
                hash<PartitionInfo> child_info(child);
                children{child_info.name} = getPartitionDescriptionUnlocked(child_info);
            }
            rv.subpartitions = children;
        }

        *hash<auto> driver = getPartitionDescriptionDriverOptionsImpl(pi);
        if (driver) {
            rv.driver = driver;
        }
        return rv;
    }

    private ensurePartitionsHashUnlocked() {
        if (!partitions) {
            hash<string, PartitionInfo> ph();
            partitions = ph;
        }
    }

    private clearPartitionsUnlocked() {
        delete partitions;
        partitionsLoaded = False;
    }

    private bool partitionSpecsHaveComparableBounds(hash<PartitionSpec> ps) {
        return !ps.is_default && exists ps.bound_from && exists ps.bound_to;
    }

    private bool partitionSpecsHaveComparableDefinition(hash<PartitionSpec> ps) {
        return partitionSpecsHaveComparableBounds(ps) || (ps.method == "list" && ps.values)
            || (ps.method == "hash" && exists ps.modulus && exists ps.remainder);
    }

    private bool partitionSpecsMatch(hash<PartitionSpec> left, hash<PartitionSpec> right) {
        if (left.method != right.method || left.is_default != right.is_default) {
            return False;
        }
        if (left.is_default) {
            return True;
        }
        switch (left.method) {
            case "range":
                return partitionSpecsHaveComparableBounds(left) && partitionSpecsHaveComparableBounds(right)
                    && left.bound_from == right.bound_from && left.bound_to == right.bound_to;
            case "list": {
                if (!left.values || !right.values || left.values.size() != right.values.size()) {
                    return False;
                }
                hash<string, bool> right_values;
                foreach auto value in (right.values) {
                    right_values{getPartitionValueKey(value)} = True;
                }
                foreach auto value in (left.values) {
                    if (!right_values.hasKey(getPartitionValueKey(value))) {
                        return False;
                    }
                }
                return True;
            }
            case "hash":
                return exists left.modulus && exists left.remainder && exists right.modulus
                    && exists right.remainder && left.modulus == right.modulus && left.remainder == right.remainder;
        }
        return False;
    }

    private PartitionVerifiedBy getPartitionVerificationMethod(hash<PartitionSpec> requested,
            hash<PartitionInfo> actual) {
        if (requested.method == "range" && partitionSpecsMatch(requested, actual)) {
            return PartitionVerifiedBy::Bounds;
        }
        if (inlist(requested.method, ("list", "hash")) && partitionSpecsMatch(requested, actual)) {
            return PartitionVerifiedBy::Definition;
        }
        return PartitionVerifiedBy::Name;
    }

    private bool partitionSqlExecutedByCallback(*hash<auto> opt) {
        return opt && opt.sql_callback && opt.sql_callback_executed;
    }

    #! returns @ref True "True" if partition lifecycle DDL must be executed in the database
    /** Partition lifecycle methods must not decide whether to issue DDL from the \a inDb cache flag alone; that
        flag only reports whether configuration has already been read from (or created in) the database, so a
        table object created by name has it set to @ref False "False" until something loads the object.  Deciding
        from that snapshot made a lifecycle call on a freshly-constructed object a silent no-op: the operation
        returned successfully, any enclosing commit committed an empty transaction, and the partition was left in
        place.

        Objects with manual edits keep their description-only behavior; any other object that is not yet known to
        be in the database is resolved against the database before the decision is made.

        @return @ref True "True" if the operation must be executed in the database, @ref False "False" if it
        applies to the table description only

        @note the table lock must be held when calling this method

        @see
        - @ref inDb()
        - @ref checkExistence()

        @since SqlUtil 3.2.0
    */
    private bool partitionLifecycleExecutesUnlocked() {
        if (inDb) {
            return True;
        }
        if (manual) {
            return False;
        }
        # checkExistenceImpl() sets inDb when the table exists in the database
        return checkExistenceImpl();
    }

    private clearPartitionCache() {
        defer_thread_cancel(sub () {
            l.lock();
            on_exit l.unlock();
            clearPartitionsUnlocked();
        });
    }

    private assertNontransactionalPartitionExecution() {
        if (ds.currentThreadInTransaction()) {
            throw "PARTITION-TRANSACTION-ERROR", sprintf("%s: concurrent partition maintenance cannot run while "
                "the calling thread is in a transaction", getDesc());
        }
    }

    private execNontransactionalPartitionSql(string sql) {
        assertNontransactionalPartitionExecution();
        # keeps the code that chose the connection (qore#8320)
        Datasource exec_ds = cast<Datasource>(ds.newDatasource());
        exec_ds.setAutoCommit(True);
        exec_ds.open();
        exec_ds.execRaw(sql);
    }

    private hash<auto> getAddPartitionOptions() {
        return PartitionCreationOptions + getAddPartitionOptionsImpl();
    }

    private hash<auto> getDropPartitionOptions() {
        return PartitionLifecycleOptions + getDropPartitionOptionsImpl();
    }

    private hash<auto> getTruncatePartitionOptions() {
        return PartitionLifecycleOptions + getTruncatePartitionOptionsImpl();
    }

    private hash<auto> getDetachPartitionOptions() {
        return PartitionLifecycleOptions + getDetachPartitionOptionsImpl();
    }

    private hash<auto> getExchangePartitionOptions() {
        return PartitionExchangeOptions + getExchangePartitionOptionsImpl();
    }

    private list<hash<auto>> getTableStorageShape() {
        l.lock();
        on_exit l.unlock();

        getColumnsUnlocked();
        list<hash<auto>> rv = ();
        foreach AbstractColumn column in (columns.iterator()) {
            string native_type = column.getNativeTypeString().lwr();
            trim native_type;
            native_type = regex_subst(native_type, "\\s+", " ", RE_Global);
            rv += {
                "name": column.name,
                "native_type": native_type,
                "nullable": column.nullable,
            };
        }
        return rv;
    }

    private validatePartitionExchangeTarget(AbstractTable exchange_table) {
        # the policy of the caller for a table object first, as for the source of an insert-select: the exchange
        # moves the data of the partition into the table of the object (qore#8947)
        getSubtableFromObject(exchange_table);
        {
            l.lock();
            on_exit l.unlock();
            assertPartitionExchangeSupportUnlocked();
        }
        if (!exchange_table.usesDatasource(ds)) {
            throw "DATASOURCE-ERROR", sprintf("%s: partition exchange target %s must use the same "
                "AbstractDatasource object", getDesc(), exchange_table.getDesc());
        }
        if (exchange_table == self) {
            throw "PARTITION-ERROR", sprintf("%s: a partition cannot be exchanged with its parent table", getDesc());
        }
        if (exchange_table.getPartitionStrategy()) {
            throw "PARTITION-ERROR", sprintf("%s: exchange target %s must be a standalone nonpartitioned table",
                getDesc(), exchange_table.getDesc());
        }
        {
            on_error rethrow "PARTITION-ERROR", sprintf("%s: exchange target %s is not storage-compatible: %s",
                getDesc(), exchange_table.getDesc(), $1.desc), $1.arg;
            validateTableShape(exchange_table);
        }
        if (!exchange_table.emptyData()) {
            throw "PARTITION-ERROR", sprintf("%s: partition exchange target %s must be empty", getDesc(),
                exchange_table.getDesc());
        }
    }

    private validatePartitionStrategyAlignmentUnlocked(AbstractTable t) {
        *hash<PartitionStrategy> source = normalizePartitionStrategyForAlignmentUnlocked(
            getPartitionStrategyUnlocked());
        *hash<PartitionStrategy> target = t.normalizePartitionStrategyForAlignmentUnlocked(
            t.getPartitionStrategyUnlocked());

        if (!source && !target) {
            return;
        }
        if (source != target) {
            throw "PARTITION-ERROR", sprintf("cannot align partition strategy for %s to %s; normalized existing: "
                "%s; normalized desired: %s", getDesc(), t.getDesc(),
                DataProvider::AbstractDataProvider::getErrorValue(source),
                DataProvider::AbstractDataProvider::getErrorValue(target));
        }
    }

    #! returns the semantic partition strategy used for alignment comparison
    /** Derived catalog metadata is excluded by the driver hook.  Ordered partition columns, the normalized
        automatic-partition policy, and structurally meaningful driver configuration are retained.

        @note the table lock must be held when calling this method

        @since SqlUtil 3.0.0
    */
    private *hash<PartitionStrategy> normalizePartitionStrategyForAlignmentUnlocked(*hash<PartitionStrategy> strategy) {
        if (!strategy) {
            return;
        }

        hash<PartitionStrategy> rv({
            "method": strategy.method,
            "columns": strategy.columns,
        });
        *hash<auto> auto_policy = normalizePartitionAutoPolicyForAlignmentImpl(strategy.auto);
        if (auto_policy) {
            rv.auto = auto_policy;
        }
        *hash<auto> driver = normalizePartitionStrategyDriverForAlignmentImpl(strategy);
        if (driver) {
            rv.driver = driver;
        }
        if (strategy.subpartition) {
            hash<PartitionStrategy> child(strategy.subpartition);
            rv.subpartition = normalizePartitionStrategyForAlignmentUnlocked(child);
        }
        return rv;
    }

    #! returns a list of SQL strings required to align the table to the table given as an argument
    /** if the tables are identical then an empty list is returned

        The table keeps only what its template has: a column, index, constraint or trigger of the table that the
        template does not have is dropped, unless the \c omit option leaves out its kind.  An index or constraint
        with the definition of one of the template under another name is renamed instead, and the index of a primary
        key, unique constraint or foreign constraint, such as the index that MySQL creates for a foreign constraint,
        is kept or dropped with its constraint.

        @par Example:
        @code{.py}
list<auto> l = table.getAlignSql(table2);
        @endcode

        A rename in \c column_map also renames the local column in indexes, primary keys, unique constraints and
        foreign keys before comparison, preserving its position in composite keys.

        @param t the template table that the current table will be compared to
        @param opt a hash of options for the SQL creation string; see @ref SqlUtil::AbstractTable::AlignTableOptions
        for common options; each driver can support additional driver-specific options

        @return a list of SQL strings required to align the structure and configuration of the current table with that
        of the AbstractTable argument; if the tables are identical then an empty list is returned

        @throw ALIGN-TABLE-ERROR the argument must be of the same class as the current object; template table has no
        columns
        @throw OPTION-ERROR invalid or unsupported option passed

        @note if the @ref sql_callback_executed "sql_callback_executed option" is @ref True "True" in \a opt, then the
        changes are also effected in the current object, if not, then they are not (see @ref sql_callback_executed for
        more information)
        @throw TIMESTAMP-ZONE-ALIGNMENT-ERROR populated timestamp conversion without a valid explicit zone
        @throw TIMESTAMP-ZONE-ALIGNMENT-NOT-SUPPORTED a zone conversion requires a manual migration
        @throw TIMESTAMP-ZONE-ALIGNMENT-RECOVERY an unfinished Oracle redefinition requires inspection
        @throw TRIGGER-ERROR a partition template declares a trigger whose name matches a trigger cloned from its
        partitioned parent with a conflicting definition (PostgreSQL 13+)
        @throw TRIGGER-WHEN-NORMALIZATION-ERROR a trigger \c WHEN expression could not be deparsed on the server for
        a reason other than an error in the expression itself (PostgreSQL: a role lacking \c TEMP privilege, a
        read-only session, or another server error); the alignment also runs temporary DDL on the server

        @note in a transaction of the caller that is already aborted (PostgreSQL: SQLSTATE \c 25P02) the alignment
        raises an error: the driver's error of the statement that the server refuses, or
        \c TRIGGER-WHEN-NORMALIZATION-ERROR naming SQLSTATE 25P02; it is never classified as an error in a trigger
        \c WHEN expression

        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection or, when the alignment renames the table,
        change a table of the \c db_table_cache option that the rename changes (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    list<auto> getAlignSql(AbstractTable t, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("getAlignSql", True);
        }
        # the method takes SQL text from the caller (a template table, whose description has SQL text that the alignment
        # writes, and that some drivers run on the connection to compare it), which runs on the connection: code
        # restricted from database access calls it only on an object that it created, as for tryExecRaw(); the check is
        # in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        return alignTable(t, opt);
    }

    #! Checks schema-wide timestamp changes under catalog names before generating any DDL.
    /** The returned function applies that checked plan to the table copy used for preview or to the live
        table when the SQL callback executes the rename. Both use the same source column population check.
        @throw TIMESTAMP-ZONE-ALIGNMENT-ERROR a populated conversion requires a valid explicit zone
        @throw TIMESTAMP-ZONE-ALIGNMENT-NOT-SUPPORTED a populated conversion requires a manual migration
        @throw TIMESTAMP-ZONE-ALIGNMENT-RECOVERY an unfinished Oracle redefinition requires inspection
        @throw TRIGGER-ERROR as for getAlignSql(), raised when the returned code is run
        @throw TRIGGER-WHEN-NORMALIZATION-ERROR as for getAlignSql(), raised when the returned code is run
        @throw PERMISSION-DENIED the @ref sql_callback_executed "sql_callback_executed option" was given by code that is
        restricted from database access and may not use the table's connection (see @ref sqlutil_sandbox_object_changes;
        since %SqlUtil 3.11.0)
    */
    *code<list<auto>()> prepareSchemaTableAlignment(AbstractTable t, *hash<auto> opt) {
        # the option applies the change that the SQL makes to this object, which other code may share (qore#8947)
        if (opt.sql_callback_executed) {
            checkCallerMayChangeObject("prepareSchemaTableAlignment", True);
        }
        # the method takes SQL text from the caller (a template table, whose description has SQL text that the alignment
        # writes, and that some drivers run on the connection to compare it), which runs on the connection: code
        # restricted from database access calls it only on an object that it created, as for tryExecRaw(); the check is
        # in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        auto prepared = prepareTimestampAlignments(t, opt);
        if (!prepared) {
            return NOTHING;
        }
        return list<auto> sub () { return alignTable(t, opt, prepared); };
    }

    private:internal list<auto> alignTable(AbstractTable t, *hash<auto> opt,
            *hash<string, code<list<auto>(AbstractTable, AbstractColumn)>> prepared) {
        if (self.className() != t.className())
            throw "ALIGN-TABLE-ERROR", sprintf("cannot align %s of class %y with %s of class %y", getDesc(),
                self.className(), t.getDesc(), t.className());

        hash<auto> ato = getAlignTableOptions();

        validateOptionsIntern("OPTION-ERROR", ato, \opt);

        # convert table alignment omission options to a hash and check
        opt.omit = getCheckOmissionOptions(opt.omit, "ALIGN-TABLE-ERROR");

        l.lock();
        on_exit l.unlock();
        # lock "template" table
        t.l.lock();
        on_exit t.l.unlock();

        # cache tables if not already cached
        if (!t.manual) {
            t.cacheUnlocked(opt);
        }

        if (!manual) {
            # if the table does not exist, then just return the create table strings for the template table
            if (!checkExistenceImpl())
                return t.getCreateSqlUnlocked(opt, False);

            # use db_table_cache for table_cache when caching DB objects
            *hash<auto> db_opt = {} + opt;
            db_opt.table_cache = remove db_opt.db_table_cache;
            cacheUnlocked(db_opt);
        }

        if (!t.columns || t.columns.empty()) {
            throw "ALIGN-TABLE-ERROR", sprintf("cannot align %s with %s: %y has no columns", getDesc(), t.getDesc(),
                t.name);
        }

        if (!columns) {
            columns @= new Columns();
        }

        # the copy that the SQL is made from without the executed option is the library's own (qore#8947)
        AbstractTable this = opt.sql_callback_executed ? self : workingCopy();
        this.validatePartitionStrategyAlignmentUnlocked(t);

        return this.getAlignSqlUnlocked(t, opt, prepared);
    }

    #! Checks for interrupted driver-specific table migrations before column or table alignment
    /** @throw TIMESTAMP-ZONE-ALIGNMENT-RECOVERY an unfinished Oracle redefinition requires inspection
        @since SqlUtil 3.11.0
    */
    checkAlignmentRecovery() {
    }

    #! Checks populated timestamp changes under the catalog names before a callback can execute any DDL
    private:internal hash<string, code<list<auto>(AbstractTable, AbstractColumn)>> prepareTimestampAlignments(
            AbstractTable target, *hash<auto> opt) {
        checkAlignmentRecovery();
        hash<string, code<list<auto>(AbstractTable, AbstractColumn)>> plans = {};
        Columns desired = target.describeIntern();
        foreach AbstractColumn current in (describeIntern().iterator()) {
            string dest = opt.column_map{current.name} ?? current.name;
            if (desired.hasKey(dest) && current.changesTimestampZone(desired{dest})) {
                plans{dest} = current.prepareTimestampAlignment(self, desired{dest}, opt, target.getName());
            }
        }
        return plans;
    }

    # A constraint's members need not expose the column names through the inherited member gate (qore#9372).
    private:internal static renameAlignmentColumn(Columns cols, string old_name, string new_name) {
        if (cols.hasKey(old_name)) {
            cols.memberGate(old_name).setDdlName(new_name);
            cols.renameKey(old_name, new_name);
        }
    }

    private list<auto> getAlignSqlUnlocked(AbstractTable t, *hash<auto> opt,
            *hash<string, code<list<auto>(AbstractTable, AbstractColumn)>> prepared) {
        auto timestamp_changes = prepared ?? prepareTimestampAlignments(t, opt);
        list<auto> l = ();

        *hash<string, bool> preserved_checks = alignCollectPreservedChecksUnlocked(t, opt);

        # check name
        alignRenameTableUnlocked(t, opt, \l);

        bool uixc = uniqueIndexCreatesConstraintImpl();

        # process column_map: rename columns
        alignRenameColumnsUnlocked(opt, \l);

        # before modifying columns, rename indexes constraints and drop any excess indexes and constraints
        *AbstractIndex removed_pk_index = alignRenameAndDropIndexesUnlocked(t, opt, preserved_checks, uixc, \l);

        # process constraint_map: rename constraints, and drop excess unique, foreign, and other constraints
        alignRenameAndDropConstraintsUnlocked(t, opt, preserved_checks, \l);

        # see if we need to drop the primary key
        alignDropPrimaryKeyUnlocked(t, opt, removed_pk_index, \l);

        # the driver refuses the changes that its database cannot make with any version before a column is aligned,
        # so that a column change that only some versions of the database cannot make does not hide them
        checkAlignChangesImpl(t, opt);

        # align columns
        alignColumnsUnlocked(t, opt, timestamp_changes, \l);

        # align indexes
        alignIndexesUnlocked(t, opt, \l);

        # check for primary key differences
        alignPrimaryKeyUnlocked(t, opt, \l);

        # align foreign constraints
        alignForeignConstraintsUnlocked(t, opt, \l);

        # align other constraints
        alignConstraintsUnlocked(t, opt, preserved_checks, uixc, \l);

        # check for table-specific alignment actions before triggers
        {
            *list fl = getAlignSqlImpl(t, opt);
            if (fl)
                l += fl;
        }

        # align triggers
        alignTriggersUnlocked(t, opt, \l);

        # issue #1483: the comment of the table
        if (supportsTableComments()) {
            # read without locking the template, as its other attributes are read here
            *string comment = t.getCommentUnlocked();
            if ((comment ?? "") != (getCommentUnlocked() ?? "")) {
                l += AbstractDatabase::doCallback(opt, getTableCommentSqlImpl(comment), AbstractDatabase::AC_Modify,
                    "table comment", name, name);
                table_comment = comment;
            } else {
                AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_Unchanged, "table comment", name, name);
            }
        }

        return l;
    }

    private:internal *hash<string, bool> alignCollectPreservedChecksUnlocked(AbstractTable t, *hash<auto> opt) {
        *hash<string, bool> preserved_checks;
        if (t.has_check_description) {
            foreach AbstractConstraint c in (constraints.iterator()) {
                if (!(c instanceof AbstractCheckConstraint)) {
                    continue;
                }
                AbstractCheckConstraint ck = cast<AbstractCheckConstraint>(c);
                if (ck.preserve_reason) {
                    string cname = ck.getName();
                    if ((!t.primaryKey.empty() && t.primaryKey.getName() == cname)
                            || t.foreignConstraints.hasKey(cname)
                            || (t.constraints.hasKey(cname) && !(t.constraints{cname} instanceof AbstractCheckConstraint))) {
                        throw "ALIGN-TABLE-ERROR", sprintf("constraint name %y belongs to a preserved check (%s)",
                            cname, ck.preserve_reason);
                    }
                    preserved_checks{cname} = True;
                    AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_Unchanged, "check constraint",
                        cname, name, "preserved: " + ck.preserve_reason);
                    foreach string col in (ck.catalog_columns) {
                        if (!t.columns.hasKey(opt.column_map{col} ?? col)) {
                            throw "ALIGN-TABLE-ERROR", sprintf("cannot drop column %y used by preserved check %y (%s)",
                                col, ck.getName(), ck.preserve_reason);
                        }
                    }
                }
            }
        }
        return preserved_checks;
    }

    #! Returns True if this table and the template table \a t name the same table for alignment (no rename needed)
    private bool sameTableNameForAlign(AbstractTable t) {
        return name == t.name;
    }

    private:internal alignRenameTableUnlocked(AbstractTable t, *hash<auto> opt, reference<list<auto>> l) {
        if (!sameTableNameForAlign(t)) {
            # the comment of the table is read under its name before the rename: it is compared below, after the
            # name has changed (issue #6721)
            if (supportsTableComments()) {
                getCommentUnlocked();
            }
            # a rename with the option changes the table cache as well: it is checked before the callback runs the
            # SQL, so that a refusal changes nothing (qore#8947)
            if (opt.sql_callback_executed && opt.db_table_cache) {
                opt.db_table_cache.checkCallerMayRename(name);
            }
            # the SQL is made under the lock that the caller holds: getRenameSql() takes it (issue #6721)
            l += AbstractDatabase::doCallback(opt, getRenameSqlImpl(t.name), AbstractDatabase::AC_Rename, "table",
                name, NOTHING, t.name);
            # a table whose SQL is executed by the callback is renamed in the table cache too, as by getRenameSql()
            if (opt.sql_callback_executed) {
                doRenameIntern(t.name, opt.db_table_cache);
            } else {
                onTableRenamed(t.name);
            }
        }
    }

    private:internal alignRenameColumnsUnlocked(*hash<auto> opt, reference<list<auto>> l) {
        HashIterator i(opt.column_map);
        while (i.next()) {
            string key = i.getKey();
            if (!columns.hasKey(key))
                continue;
            string value = i.getValue();
            #printf("%s rename %s -> %s cols: %y\n", name, key, value, columns.keys());
            AbstractColumn c = columns.memberGate(key);
            l += AbstractDatabase::doCallback(opt, c.getRenameSql(self, value), AbstractDatabase::AC_Rename,
                "column", c.name, name, value);
            columns.renameKey(key, value);
            c.setDdlName(value);

            foreach AbstractIndex ix in (indexes.iterator()) {
                renameAlignmentColumn(ix.columns, key, value);
            }
            if (primaryKey) {
                renameAlignmentColumn(primaryKey, key, value);
            }
            foreach AbstractConstraint ct in (constraints.iterator()) {
                if (ct instanceof AbstractUniqueConstraint) {
                    AbstractUniqueConstraint uk = ct;
                    renameAlignmentColumn(uk, key, value);
                }
            }
            foreach AbstractForeignConstraint fk in (foreignConstraints.iterator()) {
                renameAlignmentColumn(fk, key, value);
            }
        }
    }

    private:internal *AbstractIndex alignRenameAndDropIndexesUnlocked(AbstractTable t, *hash<auto> opt,
            *hash<string, bool> preserved_checks, bool uixc, reference<list<auto>> l) {
        # process index_map: rename indexes
        HashIterator i(opt.index_map);
        while (i.next()) {
            string key = i.getKey();
            if (indexes.hasKey(key)) {
                AbstractIndex ix = indexes{key};
                string value = i.getValue();
                # an index that the database cannot rename keeps its name in the database
                if (ix.supportsRename()) {
                    l += AbstractDatabase::doCallback(opt, ix.getRenameSql(getSqlName(), value),
                        AbstractDatabase::AC_Rename, "index", ix.name, name, value);
                }
                renameIndexUnlocked(ix, value);
            }
        }

        *AbstractIndex removed_pk_index;
        if (!opt.omit.indexes) {
            # check for indexes with different names than in the template and rename them automatically
            foreach AbstractIndex ix in (indexes.iterator()) {
                if (!t.indexes.hasKey(ix.name)
                    && t.indexes
                    && (*AbstractIndex other = t.indexes.findEqual(ix))
                    && !indexes.hasKey(other.name)
                    # where keys have indexes of their own that are not ordinary indexes, the name of a key that the
                    # table has or takes in the alignment is the name of the key's index: another index is not renamed
                    # to it (qore#9636)
                    && !(keysHaveUnlistedIndexesImpl()
                        && tableKeyTakesNameUnlocked(t, other.name, opt, preserved_checks))) {
                    # rename index; one that the database cannot rename is the template's index under its name in
                    # the database
                    if (ix.supportsRename()) {
                        l += AbstractDatabase::doCallback(opt, ix.getRenameSql(getSqlName(), other.name),
                            AbstractDatabase::AC_Rename, "index", ix.name, name, other.name);
                    }
                    renameIndexUnlocked(ix, other.name);
                }
            }

            # check for indexes not in the template and drop them
            foreach AbstractIndex ix in (indexes.iterator()) {
                if (!t.indexes.hasKey(ix.name)) {
                    # make sure there is no unique constraint or primary key for the unique index if the "index"
                    # option is supported in which case update the constraint to be based on the index and do not drop
                    # the index
                    if (ix.unique && !t.primaryKey.empty() && t.primaryKey.matchKeys(ix.columns)) {
                        # the index of a unique constraint, found by its name or by the index (a constraint can use an
                        # index of another name), cannot be the base of the primary key: a constraint that the
                        # template does not have drops it, and a database refuses an index that another constraint
                        # uses; the index is left to its constraint (a database that links them refuses to drop the
                        # index first), and the primary key gets an index of its own (issue #6734)
                        bool constraint_index;
                        foreach AbstractColumnConstraint csc in ((getAllSupportingConstraints(ix.name) ?? ())
                                + (ix.getAllSupportingConstraints() ?? ())) {
                            if (csc instanceof AbstractUniqueConstraint) {
                                constraint_index = True;
                                break;
                            }
                        }
                        if (constraint_index) {
                            continue;
                        }
                        if (t.primaryKey.setIndexBase(ix.name)) {
                            ix.setSupportingConstraint(primaryKey);
                            continue;
                        }
                    } else {
                        # see if a unique or fk constraint with the same name and columns exists
                        bool supporting_constraint;
                        foreach AbstractColumnConstraint csc in (getAllSupportingConstraints(ix.name)) {
                            if (csc.matchKeys(ix.columns) && csc.setIndexBase(ix.name)) {
                                ix.setSupportingConstraint(csc);
                                supporting_constraint = True;
                                break;
                            }
                        }
                        if (supporting_constraint) {
                            continue;
                        }
                        # a foreign constraint with the same name and columns that the alignment of another table of
                        # the schema dropped first, because the key that it references changes, is the table's, as
                        # when the table is aligned first
                        *SchemaForeignConstraintAlignment fka = opt.foreign_constraint_alignment;
                        if (fka) {
                            *AbstractForeignConstraint fk = fka.getDroppedForeignConstraint(name, ix.name);
                            if (fk && fk.matchKeys(ix.columns)) {
                                continue;
                            }
                        }
                    }
                    # the foreign constraints that reference a unique index are dropped before it
                    if (ix.unique) {
                        l += getDropReferencingForeignConstraintsSqlUnlocked(ix.columns.keys(), opt);
                    }
                    # on a database that links constraints to indexes, the constraints that the index supports are
                    # dropped, and a unique constraint or primary key is dropped with its index; otherwise, and for
                    # an index that supports no constraint, the index is dropped
                    bool dropped;
                    if (constraintsLinkedToIndexesImpl()) {
                        foreach AbstractColumnConstraint csc in (ix.getAllSupportingConstraints()) {
                            code rmv;
                            AbstractConstraint c = findDropConstraintUnlocked(csc.getName(), \rmv);

                            l += AbstractDatabase::doCallback(opt, c.getDropSql(getSqlName()),
                                AbstractDatabase::AC_Drop, "constraint", c.getName(), name);
                            rmv();
                            if (csc instanceof AbstractColumnSupportingConstraint) {
                                dropped = True;
                            }
                        }
                    }
                    if (!primaryKey.empty() && t.primaryKey.empty() && primaryKey.getIndex() == ix.name
                            && !constraintsLinkedToIndexesImpl()) {
                        # Oracle drops the primary key with KEEP INDEX. Its index can only be dropped afterwards.
                        removed_pk_index = ix;
                    } else if (!dropped) {
                        l += AbstractDatabase::doCallback(opt, ix.getDropSql(getSqlName()),
                            AbstractDatabase::AC_Drop, "index", ix.name, name);
                    }
                    if (uixc) {
                        *AbstractUniqueConstraint c = ix.getSupportingConstraint();
                        if (c && constraints.hasKey(c.getName()))
                            constraints.take(c.getName());
                    }
                    indexes.tryTake(ix.name);
                }
            }
        }
        return removed_pk_index;
    }

    private:internal alignRenameAndDropConstraintsUnlocked(AbstractTable t, *hash<auto> opt,
            *hash<string, bool> preserved_checks, reference<list<auto>> l) {
        HashIterator i(opt.constraint_map);
        while (i.next()) {
            string key = i.getKey();
            string value = i.getValue();
            if (preserved_checks{key} || preserved_checks{value}) {
                continue;
            }
            *AbstractConstraint c;
            if (foreignConstraints.hasKey(key)) {
                c = foreignConstraints{key};
                foreignConstraints.renameKey(key, value);
            }
            else if (constraints.hasKey(key)) {
                c = constraints{key};
                constraints.renameKey(key, value);
            }
            else if (!primaryKey.empty() && primaryKey.getName() == key)
                c = primaryKey;

            if (c) {
                # a constraint that the database cannot rename keeps its name in the database
                if (c.supportsRename()) {
                    l += AbstractDatabase::doCallback(opt, c.getRenameSql(getSqlName(), value),
                        AbstractDatabase::AC_Rename, "constraint", c.getName(), name, value);
                }
                c.rename(value);
            }
        }

        # check for unique constraints with different names than in the template and rename them automatically
        foreach AbstractConstraint c in (constraints.iterator()) {
            if (!(c instanceof AbstractUniqueConstraint))
                continue;
            AbstractUniqueConstraint uk = c;
            if (!t.constraints.hasKey(uk.getName())
                && t.constraints
                && (*AbstractUniqueConstraint other = t.constraints.findEqualUniqueConstraint(uk))
                && !constraints.hasKey(other.getName())) {
                # rename constraint; one that the database cannot rename is the template's constraint under its name
                # in the database
                if (uk.supportsRename()) {
                    l += AbstractDatabase::doCallback(opt, uk.getRenameSql(getSqlName(), other.getName()),
                        AbstractDatabase::AC_Rename, "constraint", uk.getName(), name, other.getName());
                }
                constraints.renameKey(uk.getName(), other.getName());
                uk.rename(other.getName());
            }
        }

        if (!opt.omit.foreign_constraints) {
            # check for foreign constraints with different names than in the template and rename them automatically
            foreach AbstractForeignConstraint fk in (foreignConstraints.iterator()) {
                if (!t.foreignConstraints.hasKey(fk.getName())
                    && t.foreignConstraints
                    && (*AbstractForeignConstraint other = t.foreignConstraints.findEqual(fk))
                    && !foreignConstraints.hasKey(other.getName())) {
                    # rename constraint; one that the database cannot rename is the template's constraint under its
                    # name in the database
                    if (fk.supportsRename()) {
                        l += AbstractDatabase::doCallback(opt, fk.getRenameSql(getSqlName(), other.getName()),
                            AbstractDatabase::AC_Rename, "constraint", fk.getName(), name, other.getName());
                    }
                    foreignConstraints.renameKey(fk.getName(), other.getName());
                    fk.rename(other.getName());
                }
            }

            # check for foreign constraints not in the template and drop them
            foreach AbstractForeignConstraint c in (foreignConstraints.iterator()) {
                if (!t.foreignConstraints.hasKey(c.getName())) {
                    l += AbstractDatabase::doCallback(opt, c.getDropSql(getSqlName()), AbstractDatabase::AC_Drop,
                        "foreign constraint", c.getName(), name);
                    foreignConstraints.take(c.getName());
                }
            }
        }

        # check for other constraints not in the template and drop them
        foreach AbstractConstraint c in (constraints.iterator()) {
            if (!preserved_checks{c.getName()} && !t.constraints.hasKey(c.getName())) {
                if (c instanceof AbstractUniqueConstraint) {
                    l += getDropReferencingForeignConstraintsSqlUnlocked(cast<AbstractUniqueConstraint>(c).keys(),
                        opt);
                }
                l += AbstractDatabase::doCallback(opt, c.getDropSql(getSqlName()), AbstractDatabase::AC_Drop,
                    "constraint", c.getName(), name);
                constraints.take(c.getName());
                # dropping a unique constraint drops the index of the same name that it is linked to, so the index
                # is not the table's anymore: a template index with its name is created, not recreated
                if (c instanceof AbstractUniqueConstraint && constraintsLinkedToIndexesImpl()
                    && indexes.hasKey(c.getName())) {
                    indexes.take(c.getName());
                }
            }
        }
    }

    private:internal alignDropPrimaryKeyUnlocked(AbstractTable t, *hash<auto> opt, *AbstractIndex removed_pk_index,
            reference<list<auto>> l) {
        if (!t.primaryKey.empty()) {
            if (!primaryKey.empty()) {
                if (!primaryKey.equal(t.primaryKey)) {
                    # a key with the template's columns under another name is renamed later, never dropped: a drop
                    # cascades to the foreign constraints that reference the key on some databases
                    if (primaryKey.keys() != t.primaryKey.keys()) {
                        l += getDropReferencingForeignConstraintsSqlUnlocked(primaryKey.keys(), opt);
                        l += AbstractDatabase::doCallback(opt, primaryKey.getDropSql(getSqlName()),
                            AbstractDatabase::AC_Drop, "primary key", t.primaryKey.getName(), name);
                        # clear supporting constraint from index in the template since we've dropped the PK constraint
                        *string pk_index = t.primaryKey.getIndex();
                        if (pk_index && t.indexes.hasKey(pk_index))
                            t.indexes{pk_index}.setSupportingConstraint();
                        if (constraintsLinkedToIndexesImpl() && indexes.hasKey(primaryKey.getName()))
                            t.primaryKey.clearIndex();

                        delete primaryKey;
                    }
                }
            } else {
                # there is no PK in the table, so we have to remove the link from the index to the PK in the template
                *string pk_index = t.primaryKey.getIndex();
                if (pk_index && t.indexes.hasKey(pk_index))
                    t.indexes{pk_index}.setSupportingConstraint();
                # the key is added with the table's index of its name where that index is the key's declared index
                # (qore#9636); else it is added with an index of its own
                if (constraintsLinkedToIndexesImpl() && indexes.hasKey(t.primaryKey.getName())
                    && !primaryKeyTakesTableIndexUnlocked(t, opt)) {
                    t.primaryKey.clearIndex();
                }
            }
        } else if (!primaryKey.empty()) {
            l += getDropReferencingForeignConstraintsSqlUnlocked(primaryKey.keys(), opt);
            l += AbstractDatabase::doCallback(opt, primaryKey.getDropSql(getSqlName()), AbstractDatabase::AC_Drop,
                "primary key", primaryKey.getName(), name);
            delete primaryKey;
            if (removed_pk_index) {
                l += AbstractDatabase::doCallback(opt, removed_pk_index.getDropSql(getSqlName()),
                    AbstractDatabase::AC_Drop, "index", removed_pk_index.name, name);
            }
        }
    }

    private:internal alignColumnsUnlocked(AbstractTable t, *hash<auto> opt, auto timestamp_changes,
            reference<list<auto>> l) {
        # check for columns in the template that are not present or different in the current table
        foreach AbstractColumn c in (t.columns.iterator()) {
            if (!columns.hasKey(c.name)) {
                # add column to table
                l += AbstractDatabase::doCallback(opt, c.getAddColumnSql(self), AbstractDatabase::AC_Add, "column",
                    c.name, name);
            } else {
                # get any delta SQL
                list<auto> cl = timestamp_changes{c.name} ? timestamp_changes{c.name}(self, columns{c.name})
                    : columns{c.name}.getModifySql(self, c, opt);
                if (cl) {
                    on_error rethrow $1.err, sprintf("%s (%y table: %y desc: %y)", $1.desc, c.name,
                        columns{c.name}.getDescriptionHash(){"native_type", "qore_type"},
                        c.getDescriptionHash(){"native_type", "qore_type"});
                    l += AbstractDatabase::doCallback(opt, cl, AbstractDatabase::AC_Modify, "column", c.name, name,
                        NOTHING, c.getNativeTypeString());
                } else
                    AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_Unchanged, "column", c.name, name);
            }
        }

        # check for columns not in the template and drop them
        foreach AbstractColumn c in (columns.iterator()) {
            if (!t.columns.hasKey(c.name)) {
                l += getDropAllConstraintsAndIndexesOnColumnSqlUnlocked(c.name, opt);
                l += AbstractDatabase::doCallback(opt, c.getDropSql(getSqlName()), AbstractDatabase::AC_Drop,
                    "column", c.name, name);
            }
        }
    }

    private:internal alignIndexesUnlocked(AbstractTable t, *hash<auto> opt, reference<list<auto>> l) {
        if (!opt.omit.indexes) {
            # Compare the available column names once; expression parsing cannot reference newly added columns.
            bool index_expressions_available = columns.keys() == t.columns.keys();
            # check for indexes in the template that are not present or different in the current table
            foreach AbstractIndex ix in (t.indexes.iterator()) {
                if (!indexes.hasKey(ix.name)) {
                    if (keyIndexMatchesUnlocked(t, ix)) {
                        # the index of a key that the table keeps (qore#9636)
                        AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_Unchanged, "index", ix.name, name);
                        continue;
                    }
                    # add index to table
                    l += AbstractDatabase::doCallback(opt, ix.getCreateSql(getSqlName(), opt),
                        AbstractDatabase::AC_Add, "index", ix.name, name);
                } else if (!indexesEqualImpl(ix, indexes{ix.name}, index_expressions_available)) {
                    l += getDropReferencingForeignConstraintsSqlUnlocked(indexes{ix.name}.columns.keys(), opt);
                    # an index that has another name in the database is dropped by that name
                    AbstractIndex current = indexes{ix.name};
                    l += AbstractDatabase::doCallback(opt, ix.getRecreateSql(ds, getSqlName(), opt,
                        current.getDbName() != ix.name ? current : NOTHING), AbstractDatabase::AC_Recreate, "index",
                        ix.name, name);
                } else
                    AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_Unchanged, "index", ix.name, name);
            }
        }
    }

    private:internal alignPrimaryKeyUnlocked(AbstractTable t, *hash<auto> opt, reference<list<auto>> l) {
        if (!t.primaryKey.empty()) {
            if (!primaryKey.empty()) {
                # the 2 primary keys have the same columns, as a key with other columns has been dropped above; a key
                # with another name is renamed, unless the database has no name for a primary key
                if (primaryKey.getName() != t.primaryKey.getName()) {
                    if (primaryKey.supportsName() && t.primaryKey.supportsName()) {
                        l += AbstractDatabase::doCallback(opt, primaryKey.getRenameSql(getSqlName(),
                            t.primaryKey.getName()), AbstractDatabase::AC_Rename, "constraint", primaryKey.getName(),
                            name, t.primaryKey.getName());
                    }
                    primaryKey.rename(t.primaryKey.getName());
                }
            } else {
                l += AbstractDatabase::doCallback(opt, t.primaryKey.getCreateSql(getSqlName(), opt),
                    AbstractDatabase::AC_Add, "primary key", t.primaryKey.getName(), name);
            }
        }
    }

    private:internal alignForeignConstraintsUnlocked(AbstractTable t, *hash<auto> opt, reference<list<auto>> l) {
        if (!opt.omit.foreign_constraints) {
            # check for foreign constraints in the template that are not present or different in the current table
            foreach AbstractForeignConstraint c in (t.foreignConstraints.iterator()) {
                if (!foreignConstraints.hasKey(c.getName())) {
                    # add constraint to table, after the table that it references is aligned in a schema alignment
                    if (!opt.foreign_constraint_alignment
                        || !opt.foreign_constraint_alignment.deferAdd(self, getSqlName(), c)) {
                        l += AbstractDatabase::doCallback(opt, c.getCreateSql(getSqlName(), opt),
                            AbstractDatabase::AC_Add, "foreign constraint", c.getName(), name);
                    }
                } else if (!c.equal(foreignConstraints{c.getName()})) {
                    # drop current constraint
                    l += AbstractDatabase::doCallback(opt, foreignConstraints{c.getName()}.getDropSql(getSqlName()),
                        AbstractDatabase::AC_Drop, "foreign constraint", c.getName(), name);
                    # add new constraint to table, after the table that it references is aligned in a schema
                    # alignment
                    if (!opt.foreign_constraint_alignment
                        || !opt.foreign_constraint_alignment.deferAdd(self, getSqlName(), c)) {
                        l += AbstractDatabase::doCallback(opt, c.getCreateSql(getSqlName(), opt),
                            AbstractDatabase::AC_Add, "foreign constraint", c.getName(), name);
                    }
                } else {
                    AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_Unchanged, "foreign constraint",
                        c.getName(), name);
                }
            }
        }
    }

    private:internal alignConstraintsUnlocked(AbstractTable t, *hash<auto> opt, *hash<string, bool> preserved_checks,
            bool uixc, reference<list<auto>> l) {
        # check for other constraints in the template that are not present or different in the current table
        foreach AbstractConstraint c in (t.constraints.iterator()) {
            if (preserved_checks{c.getName()}) {
                continue;
            }
            # a unique constraint that a unique index of the template creates is added, recreated and dropped with
            # the index above
            if (uixc && t.isUniqueIndexConstraintUnlocked(c)) {
                continue;
            }
            if (!constraints.hasKey(c.getName())) {
                # add constraint to table
                l += AbstractDatabase::doCallback(opt, c.getCreateSql(getSqlName(), opt), AbstractDatabase::AC_Add,
                    "constraint", c.getName(), name);
            } else if (!constraintsEqualForAlignment(c, constraints{c.getName()}, t.has_check_description)) {
                if (constraints{c.getName()} instanceof AbstractUniqueConstraint) {
                    l += getDropReferencingForeignConstraintsSqlUnlocked(
                        cast<AbstractUniqueConstraint>(constraints{c.getName()}).keys(), opt);
                }
                # drop current constraint
                l += AbstractDatabase::doCallback(opt, constraints{c.getName()}.getDropSql(getSqlName()),
                    AbstractDatabase::AC_Drop, "constraint", c.getName(), name);
                if (c instanceof AbstractUniqueConstraint && constraints{c.getName()} instanceof AbstractUniqueConstraint
                    && constraintsLinkedToIndexesImpl() && indexes.hasKey(c.getName()))
                    cast<AbstractUniqueConstraint>(c).clearIndex();

                # add new constraint to table
                l += AbstractDatabase::doCallback(opt, c.getCreateSql(getSqlName(), opt), AbstractDatabase::AC_Add,
                    "constraint", c.getName(), name);
            } else
                AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_Unchanged, "constraint", c.getName(), name);
        }
    }

    private:internal alignTriggersUnlocked(AbstractTable t, *hash<auto> opt, reference<list<auto>> l) {
        if (!opt.omit.triggers) {
            # check for triggers not in the template and drop them
            # do this before adding for dbs like mysql that cannot support multiple triggers with the same action on the same table
            foreach AbstractTrigger trig in (triggers.iterator()) {
                if (!t.triggers.hasKey(trig.name)) {
                    l += AbstractDatabase::doCallback(opt, trig.getDropSql(getSqlName()), AbstractDatabase::AC_Drop,
                        "trigger", trig.name, name);
                }
            }

            # check for triggers in the template that are not present or different in the current table
            foreach AbstractTrigger trig in (t.triggers.iterator()) {
                if (!triggers.hasKey(trig.name)) {
                    if (hasClonedTriggerImpl(trig)) {
                        AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_Unchanged, "trigger", trig.name,
                            name);
                        continue;
                    }
                    # add trigger to table
                    l += AbstractDatabase::doCallback(opt, trig.getCreateSql(getSqlName(), opt), AbstractDatabase::AC_Add,
                        "trigger", trig.name, name);
                } else if (!triggersEqualImpl(trig, triggers{trig.name})) {
                    # drop current trigger
                    l += AbstractDatabase::doCallback(opt, triggers{trig.name}.getDropSql(getSqlName()),
                        AbstractDatabase::AC_Drop, "trigger", trig.name, name);
                    # add new trigger to table
                    l += AbstractDatabase::doCallback(opt, trig.getCreateSql(getSqlName(), opt),
                        AbstractDatabase::AC_Add, "trigger", trig.name, name);
                } else
                    AbstractDatabase::doOkCallback(opt, AbstractDatabase::AC_Unchanged, "trigger", trig.name, name);
            }
        }
    }

    #! Returns the comment of the table, or @ref nothing if it has none
    /** The comment is given by the @ref table_desc_hash "description" of a table made from one, otherwise it is read
        from the database once; it is always @ref nothing on a database whose driver does not support table comments

        @return the comment of the table, or @ref nothing if it has none

        @see supportsTableComments()

        @since %SqlUtil 3.11.0
    */
    *string getComment() {
        l.lock();
        on_exit l.unlock();
        return getCommentUnlocked();
    }

    #! Returns @ref True if the driver supports table comments
    /** A table comment is created and aligned with the table, and given by getComment() and in the description of
        the table, only on a database whose driver supports table comments; on others the \c "comment" key of a
        @ref table_desc_hash "table description" is ignored

        @return @ref True if the driver supports table comments; the default implementation returns @ref False

        @since %SqlUtil 3.11.0
    */
    bool supportsTableComments() {
        return False;
    }

    #! Returns the comment of the table; reads it from the database once if it is not known
    private *string getCommentUnlocked() {
        if (!table_comment_known) {
            if (supportsTableComments() && !manual) {
                *string comment = getCommentImpl();
                # an empty comment is no comment
                table_comment = comment.val() ? comment : NOTHING;
            }
            table_comment_known = True;
        }
        # a driver without table comments has none, also when a description gives one
        return supportsTableComments() ? table_comment : NOTHING;
    }

    #! Returns the SQL that sets the comment of the table when it is created, if it has a comment
    private *list<auto> getCreateTableCommentSqlUnlocked(*hash<auto> opt) {
        if (!supportsTableComments()) {
            return;
        }
        *string comment = getCommentUnlocked();
        if (!comment) {
            return;
        }
        return AbstractDatabase::doCallback(opt, getTableCommentSqlImpl(comment), AbstractDatabase::AC_Add,
            "table comment", name, name);
    }

    #! Reads the comment of the table from the database
    /** Drivers that support table comments (see supportsTableComments()) override it; the default implementation
        returns @ref nothing

        @return the comment of the table, or @ref nothing or an empty string if it has none

        @since %SqlUtil 3.11.0
    */
    private *string getCommentImpl() {
    }

    #! Returns the SQL that sets the comment of the table, or removes it
    /** Drivers that support table comments (see supportsTableComments()) override it

        @param comment the new comment; @ref nothing removes the comment

        @return the SQL statements that set the comment

        @throw COMMENT-ERROR the driver does not support table comments

        @since %SqlUtil 3.11.0
    */
    private softlist<string> getTableCommentSqlImpl(*string comment) {
        throw "COMMENT-ERROR", sprintf("%s: the %y driver does not support table comments", getDesc(),
            ds.getDriverName());
    }

    #! returns @ref True "True" if the constraint is the unique constraint of an index of the table
    /** On a database whose unique indexes are unique constraints
        (@ref uniqueIndexCreatesConstraintImpl() "uniqueIndexCreatesConstraintImpl()"), a unique index of a table
        description creates a unique constraint with the index's name and columns, which is the index

        @param c the constraint of the table to check

        @return @ref True "True" if \a c is a unique constraint with the name and the columns of an index of the table

        @note the table lock must be held when calling this method

        @since SqlUtil 3.11.0
    */
    private bool isUniqueIndexConstraintUnlocked(AbstractConstraint c) {
        if (!(c instanceof AbstractUniqueConstraint)) {
            return False;
        }
        AbstractUniqueConstraint uk = cast<AbstractUniqueConstraint>(c);
        string uk_name = uk.getName();
        return indexes.hasKey(uk_name) && uk.matchKeys(indexes{uk_name}.columns.getHash());
    }

    #! returns the SQL that drops the foreign constraints that reference a key or index of the table
    /** Called before a key or index of the table is dropped or recreated in a schema alignment
        (@ref SqlUtil::SchemaForeignConstraintAlignment "SchemaForeignConstraintAlignment"): a database that refuses
        to drop a key or index that a foreign constraint references
        (@ref foreignConstraintsDependOnKeysImpl() "foreignConstraintsDependOnKeysImpl()") gets the foreign
        constraints of the tables of the schema, including the table itself, that reference its columns dropped
        first; the alignment of their tables adds them again

        @param columns the columns of the key or index
        @param opt the alignment options

        @return the SQL that drops the foreign constraints; an empty list outside a schema alignment

        @note the table lock must be held when calling this method

        @since SqlUtil 3.11.0
    */
    private list<auto> getDropReferencingForeignConstraintsSqlUnlocked(list<string> columns, *hash<auto> opt) {
        *SchemaForeignConstraintAlignment fka = opt.foreign_constraint_alignment;
        if (!fka || !foreignConstraintsDependOnKeysImpl()) {
            return ();
        }
        list<auto> l = ();
        # the table's own foreign constraints that reference the key or index: its alignment adds them again
        if (foreignConstraints) {
            list<string> names = map $1.getName(), foreignConstraints.iterator(),
                SchemaForeignConstraintAlignment::references($1, self, columns);
            foreach string fk_name in (names) {
                l += AbstractDatabase::doCallback(opt, foreignConstraints{fk_name}.getDropSql(getSqlName()),
                    AbstractDatabase::AC_Drop, "foreign constraint", fk_name, name);
                foreignConstraints.take(fk_name);
            }
        }
        l += fka.getDropReferencingSql(self, columns, opt);
        return l;
    }

    #! returns @ref True "True" if the database refuses to drop a key or index that a foreign constraint references
    /** A schema alignment drops the foreign constraints that reference a key or index before it drops or recreates
        it on such a database; the default implementation returns @ref True "True"

        @since SqlUtil 3.11.0
    */
    private bool foreignConstraintsDependOnKeysImpl() {
        return True;
    }

    #! returns @ref True "True" if the database can add a primary key to an existing table
    /** If not, addPrimaryKey() on a table that is not in the database adds the key to the table's description only,
        to be created with the table by create(), and gives an empty string as its SQL; the default implementation
        returns @ref True "True"

        @since SqlUtil 3.13.0
    */
    private bool canAddPrimaryKeyToExistingTableImpl() {
        return True;
    }

    #! returns @ref True "True" if the database can add a foreign constraint to an existing table
    /** If not, addForeignConstraint() on a table that is not in the database adds the constraint to the table's
        description only, to be created with the table by create(), and gives an empty string as its SQL; the
        default implementation returns @ref True "True"

        @since SqlUtil 3.13.0
    */
    private bool canAddForeignConstraintToExistingTableImpl() {
        return True;
    }

    private *AbstractColumnSupportingConstraint getSupportingConstraint(string ixname) {
        if (constraints.hasKey(ixname) && constraints{ixname} instanceof AbstractColumnSupportingConstraint)
            return constraints{ixname};
    }

    private *list<AbstractColumnConstraint> getAllSupportingConstraints(string ixname) {
        list<AbstractColumnConstraint> rv;
        if (constraints.hasKey(ixname) && constraints{ixname} instanceof AbstractColumnSupportingConstraint) {
            rv += constraints{ixname};
        }
        if (foreignConstraints.hasKey(ixname)) {
            rv += foreignConstraints{ixname};
        }
        return rv;
    }

    private renameIndexUnlocked(AbstractIndex ix, string new_name) {
        string old_name = ix.name;
        indexes.renameKey(old_name, new_name);
        # an index that the database cannot rename keeps its name in the database
        ix.rename(new_name);

        # if constraints are linked to indexes, then rename any matching constraint as well
        if (constraintsLinkedToIndexesImpl()) {
            if (!primaryKey.empty() && primaryKey.getName() == old_name) {
                primaryKey.rename(new_name);
            } else {
                foreach AbstractConstraint uk in (constraints.iterator()) {
                    if (uk instanceof AbstractUniqueConstraint && uk.getName() == old_name) {
                        uk.rename(new_name);
                        constraints.renameKey(old_name, new_name);
                        break;
                    }
                }
            }
        }
    }

    #! accepts an AbstractTable argument and returns an SQL string that could be executed to align the structure and configuration of the current table with that of the argument; if the tables are identical then an empty string is returned
    /** @par Example:
        @code{.py}
string sql = table.getAlignSqlString(table2);
        @endcode

        @param t the template table that the current table will be compared to
        @param opt a hash of options for the SQL creation string; see @ref SqlUtil::AbstractTable::AlignTableOptions for common options; each driver can support additional driver-specific options

        @return an SQL string that could be executed to align the structure and configuration of the current table with that of the argument; if the tables are identical then an empty string is returned

        @throw ALIGN-TABLE-ERROR the argument must be of the same class as the current object; template table has no columns
        @throw OPTION-ERROR invalid or unsupported option passed
        @throw TIMESTAMP-ZONE-ALIGNMENT-ERROR populated timestamp conversion without a valid explicit zone
        @throw TIMESTAMP-ZONE-ALIGNMENT-NOT-SUPPORTED a zone conversion requires a manual migration
        @throw TIMESTAMP-ZONE-ALIGNMENT-RECOVERY an unfinished Oracle redefinition requires inspection
        @throw TRIGGER-ERROR as for @ref getAlignSql()
        @throw TRIGGER-WHEN-NORMALIZATION-ERROR as for @ref getAlignSql(), including the note on an aborted
        transaction of the caller
    */
    string getAlignSqlString(AbstractTable t, *hash<auto> opt) {
        # the method takes SQL text from the caller (a template table, whose description has SQL text that the alignment
        # writes, and that some drivers run on the connection to compare it), which runs on the connection: code
        # restricted from database access calls it only on an object that it created, as for tryExecRaw(); the check is
        # in this method itself, as it reads the frame of the method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        return getCreateSqlImpl(getAlignSql(t, opt));
    }

    #! returns a list of SQL strings that could be used to create indexes on the table or @ref nothing if there are no indexes on the table
    /** @par Example:
        @code{.py}
*list l = table.getCreateIndexesSql();
        @endcode

        @param opt a hash of options for the index creation string; see @ref SqlUtil::AbstractTable::IndexOptions for common options; each driver can support additional driver-specific options
        @param cache read in data from the database for uncached properties of the table

        @return a list of SQL strings that could be used to create indexes on the table or @ref nothing if there are no indexes on the table

        @throw OPTION-ERROR invalid or unsupported option passed
    */
    *list<auto> getCreateIndexesSql(*hash<auto> opt, bool cache = True) {
        validateOptionsIntern("OPTION-ERROR", getIndexOptions(), \opt);
        l.lock();
        on_exit l.unlock();
        return getCreateIndexesSqlUnlocked(opt, cache);
    }

    #! returns an SQL string that could be used to create the primary key on the table
    /** @par Example:
        @code{.py}
*string sql = table.getCreatePrimaryKeySql();
        @endcode

        @param opt a hash of options for the primary key creation string; see @ref SqlUtil::AbstractTable::ConstraintOptions for common options; each driver can support additional driver-specific options
        @param cache read in data from the database for uncached properties of the table

        @return an SQL string that could be used to create the primary key on the table or @ref nothing if there is no primary key on the table

        @throw OPTION-ERROR invalid or unsupported option passed
    */
    *string getCreatePrimaryKeySql(*hash<auto> opt, bool cache = True) {
        validateOptionsIntern("OPTION-ERROR", getConstraintOptions(), \opt);
        l.lock();
        on_exit l.unlock();
        return getCreatePrimaryKeySqlUnlocked(opt, cache);
    }

    #! returns a list of SQL strings that could be used to create foreign constraints on the table or @ref nothing if there are no foreign constraints on the table
    /** @par Example:
        @code{.py}
*list l = table.getCreateForeignConstraintsSql();
        @endcode

        @param opt a hash of options for the foreign constraint creation string; see @ref SqlUtil::AbstractTable::ForeignConstraintOptions for common options; each driver can support additional driver-specific options
        @param cache read in data from the database for uncached properties of the table

        @return a list of SQL strings that could be used to create foreign constraints on the table or @ref nothing if there are no foreign constraints on the table

        @throw OPTION-ERROR invalid or unsupported option passed
    */
    *list<auto> getCreateForeignConstraintsSql(*hash<auto> opt, bool cache = True) {
        validateOptionsIntern("OPTION-ERROR", getForeignConstraintOptions(), \opt);
        l.lock();
        on_exit l.unlock();
        return getCreateForeignConstraintsSqlUnlocked(opt, cache);
    }

    #! returns a list of SQL strings that could be used to create non-foreign constraints on the table or @ref nothing if there are no non-foreign constraints on the table
    /** @par Example:
        @code{.py}
*list l = table.getCreateConstraintsSql();
        @endcode

        @param opt a hash of options for the non-foreign constraint creation string; see @ref SqlUtil::AbstractTable::ConstraintOptions for common options; each driver can support additional driver-specific options
        @param cache read in data from the database for uncached properties of the table

        @return a list of SQL strings that could be used to create non-foreign constraints on the table or @ref nothing if there are no non-foreign constraints on the table

        @see getCreateForeignConstraintsSql()

        @throw OPTION-ERROR invalid or unsupported option passed
    */
    *list<auto> getCreateConstraintsSql(*hash<auto> opt, bool cache = True) {
        validateOptionsIntern("OPTION-ERROR", getConstraintOptions(), \opt);
        l.lock();
        on_exit l.unlock();
        return getCreateConstraintsSqlUnlocked(opt, cache);
    }

    #! returns a list of SQL strings that could be used to create other table attributes (such as comments, if supported and present) or @ref nothing if there are none
    /** @par Example:
        @code{.py}
*list l = table.getCreateMiscSql();
        @endcode

        @param opt a hash of options for the SQL creation string; see @ref TableCreationOptions for common options; each driver can support additional driver-specific options
        @param cache read in data from the database for uncached properties of the table

        @return a list of SQL strings that could be used to create other table attributes (such as comments, if supported and present) or @ref nothing if there are none

        @throw OPTION-ERROR invalid or unsupported option passed
    */
    *list<auto> getCreateMiscSql(*hash<auto> opt, bool cache = True) {
        validateOptionsIntern("OPTION-ERROR", getTableCreationOptions(), \opt);
        l.lock();
        on_exit l.unlock();
        return getCreateMiscSqlUnlocked(opt, cache);
    }

    #! returns a list of SQL strings that could be used to create triggers on the table or @ref nothing if there are no triggers on the table
    /** @par Example:
        @code{.py}
*list l = table.getCreateTriggersSql();
        @endcode

        @param opt a hash of options for the trigger creation strings; see @ref TableCreationOptions for common options; each driver can support additional driver-specific options
        @param cache read in data from the database for uncached properties of the table

        @return a list of SQL strings that could be used to create triggers on the table or @ref nothing if there are no triggers on the table

        @throw OPTION-ERROR invalid or unsupported option passed

        @see getCreateTriggersSql()
    */
    *list<auto> getCreateTriggersSql(*hash<auto> opt, bool cache = True) {
        validateOptionsIntern("OPTION-ERROR", getTableCreationOptions(), \opt);
        l.lock();
        on_exit l.unlock();
        return getCreateTriggersSqlUnlocked(opt, cache);
    }

    #! finds a row in the table with the given primary key value; if no row matches the primary key value passed then @ref nothing is returned
    /** @par Example:
        @code{.py}
*hash<auto> row = table.find(id);
        @endcode

        @throw PRIMARY-KEY-ERROR the table has no primary key or the primary key has more than one column
        */
    *hash find(auto id) {
        string cname = getPrimaryKeyColumn();

        return ds.vselectRow(sprintf("select * from %s where %s = %s", getSqlName(), getColumnSqlName(cname),
            id.typeCode() == NT_STRING ? getKeyValuePlaceholder(cname) : "%v"), (id,));
    }

    #! finds rows in the table with the given primary key values; if no row matches any primary key value passed then @ref nothing is returned
    /** @par Example:
        @code{.py}
*list rows = table.find(list);
        @endcode

        @param ids the list of primary key IDs to find; if the list is empty then @ref nothing is returned

        @return a list of hashes of rows matching the primary key IDs passed or @ref nothing if no row matches any primary key value passed

        @throw PRIMARY-KEY-ERROR the table has no primary key or the primary key has more than one column
        */
    *list find(list<auto> ids) {
        string cname = getPrimaryKeyColumn();

        if (!ids)
            return;

        list<auto> args;
        hash<auto> cond{cname} = op_in(ids);
        string sql = getSelectSqlStringIntern(("where": cond), \args);

        return ds.vselectRows(sql, args);
    }

    private string getPrimaryKeyColumn() {
        if (!primaryKey) {
            l.lock();
            on_exit l.unlock();
            getPrimaryKeyUnlocked();
        }
        if (primaryKey.empty())
            throw "PRIMARY-KEY-ERROR", sprintf("%s: has no primary key", getDesc());
        if (primaryKey.size() > 1)
            throw "PRIMARY-KEY-ERROR", sprintf("%s: has a primary key with %d columns (%y); this method can only be "
                "called on tables with a primary key with one column", getDesc(), primaryKey.size(), primaryKey.keys());
        return primaryKey.firstKey();
    }

    #! finds a row in the table with the given primary key value given as a hash; if no row matches the primary key value passed then @ref nothing is returned
    /** @par Example:
        @code{.py}
*hash<auto> row = table.find(("account_type": type, "name": name));
        @endcode

        @param row a hash giving the primary key value to find; other columns may also appear in the hash, however at least all columns of the primary key must be present

        @return a hash of the row value matching the primary key value passed or @ref nothing if no row matches the primary key value passed

        @throw PRIMARY-KEY-ERROR the table has no primary key or the the hash passed does not contain all columns of the primary key
        @throw WHERE-ERROR a value is a list for a column that takes no array; see @ref where_clauses_lists

        @note a table with a primary key with a single column can also be used with this method; just pass a hash with one key
        */
    *hash<auto> find(hash<auto> row) {
        Columns cols;
        if (!primaryKey) {
            l.lock();
            on_exit l.unlock();
            getPrimaryKeyUnlocked();
        }
        if (primaryKey.empty())
            throw "PRIMARY-KEY-ERROR", sprintf("%s: has no primary key", getDesc());
        cols = primaryKey;

        # make sure all columns of the primary key are included in the row
        foreach string k in (cols.keyIterator()) {
            if (!row.hasKey(k))
                throw "PRIMARY-KEY-ERROR", sprintf("%s: row passed is missing column %y of primary key (%y)", getDesc(), k, cols.keys());
        }

        # make query
        string sql = sprintf("select * from %s where ", getSqlName());
        # only a column that takes a list as its value can be compared with one
        sql += foldl $1 + " and " + $2, (map row{$1} instanceof list<auto>
            ? getFindListSql($1, row{$1})
            : sprintf("%s = %s", getColumnSqlName($1),
                row{$1}.typeCode() == NT_STRING ? getKeyValuePlaceholder($1) : "%v"), keys row);
        return ds.vselectRow(sql, getRowBindArgs(row));
    }

    #! Returns the SQL that compares a column with a list in @ref find(), if the column takes a list as its value
    /** @param column the name of the column
        @param value the list

        @return the SQL of the comparison

        @throw WHERE-ERROR the column takes no list, the driver binds none, or a value of the list is a list, which the
        driver binds in no array
    */
    private:internal string getFindListSql(string column, list<auto> value) {
        describeIntern();
        hash<QueryInfo> info(<QueryInfo>{
            "table": self,
            "list_context": <ListValueContext>{"table": self, "op": OP_EQ, "column": column,
                "exact_name": True},
        });
        if (!bindsListArgumentImpl() || !isListColumnIntern(info) || (map True, value, $1 instanceof list<auto>)) {
            throw "WHERE-ERROR", getListValueErrorDesc(info, column, value.size());
        }
        return sprintf("%s = %v", getColumnSqlName(column));
    }

    #! finds a single row in the table that match the row condition passed; multiple rows may match, but only one row will be returned from the database; if no row matches the condition hash passed then @ref nothing is returned
    /** @par Example:
        @code{.py}
*hash<auto> row = table.findSingle(h);
        @endcode

        @param cond a hash giving the column values to find; see @ref where_clauses for the format of this argument

        @return a hash representing a single row in the table with the given column values; multiple rows may match, but only one row will be returned from the database; if no row matches the condition hash passed then @ref nothing is returned

        @throw WHERE-ERROR unknown operator or invalid arguments given in the cond hash for the where clause

        @note this is equivalent to calling selectRow() with \c where = \c cond and \c limit = 1
        */
    *hash<auto> findSingle(*hash<auto> cond) {
        return selectRows(("where": cond, "limit": 1))[0];
    }

    #! finds all rows in the table with the given column values; a list of hashes is returned representing the rows returned
    /** @par Example:
        @code{.py}
*list<auto> rows = table.findAll(h);
        @endcode

        @param cond a hash giving the column values to find; see @ref where_clauses for the format of this argument

        @return a list of hashes is returned representing the rows returned

        @throw WHERE-ERROR unknown operator or invalid arguments given in the cond hash for the where clause

        @note this is equivalent to calling selectRows() with \c where = \c cond
        */
    *list<auto> findAll(*hash<auto> cond) {
        return selectRows(("where": cond));
    }

    #! returns a descriptive string of the datasource (without the password) and the table name (with a possible qualifier for schema, etc)
    /** Used in exception descriptions

        @since SqlUtil 1.3
    */
    string getDesc() {
        string sql_name;
        try {
            sql_name = getMessageName();
        } catch (hash<ExceptionInfo> ex) {
            # a description is given for errors, also for a table whose name cannot be an identifier
            if (ex.err != "IDENTIFIER-ERROR") {
                rethrow;
            }
            sql_name = sprintf("%y", name);
        }
        return sprintf("%s: %s %s", AbstractSqlUtilBase::makeDatasourceDesc(ds), getBaseType(), sql_name);
    }

    #! returns the name of the table for messages: its name in SQL, without the schema when it is the default schema of the connection
    /** The default schema of some databases is named after the connection (Oracle: the user name, MySQL: the
        database name), which messages do not show, as the description of the datasource in them does not (see
        @ref Qore::SQL::AbstractDatasource::getMaskedDescription() "AbstractDatasource::getMaskedDescription()");
        a table in another schema is named with its schema.  This implementation returns getSqlName(); the
        DB-specific classes whose default schema is named after the connection omit it.

        @return the name of the table for messages

        @throw IDENTIFIER-ERROR the name cannot be an identifier

        @see getDesc()

        @since %SqlUtil 3.11.0 (issue #7018)
    */
    string getMessageName() {
        return getSqlName();
    }

    #! returns the base type of the underlying object (normally \"table\", some DB-specific implementations may support others like \c "view")
    string getBaseType() {
        return "table";
    }

    #! returns the name of the table to be used in SQL (with a possible qualifier for schema, etc)
    /** Each part of the name is an SQL identifier as @ref getSqlIdentifier() returns it: as given if it is an
        ordinary name, otherwise quoted and escaped for the database; see @ref sql_identifiers

        @throw IDENTIFIER-ERROR a part of the name cannot be an identifier on the database
    */
    string getSqlName() {
        return getSqlIdentifier(name);
    }

    #! returns the column name for use in SQL strings
    /** @param col the name of the column

        @return the name of the column as an SQL identifier as @ref getSqlIdentifier() returns it: as given if it is
        an ordinary name that is not a reserved word, otherwise quoted and escaped for the database; see
        @ref sql_identifiers

        @throw IDENTIFIER-ERROR the name cannot be an identifier on the database

        @since SqlUtil 3.11.0 a name that is not an ordinary name is quoted and escaped; before, only a reserved word
        was quoted, and any other name was returned as given
    */
    string getColumnSqlName(string col) {
        return getSqlIdentifier(col);
    }

    #! returns a column alias for SQL, as an identifier that names the result key exactly as given
    /** An alias names a key of the result of a query, so it is returned as @ref getColumnSqlName() returns a column
        name, except by a driver whose identifier rule changes the case of a quoted name (such as one that gives a
        quoted name in upper case, as unquoted names are stored), which returns it quoted in the exact case given, so
        that an alias that works with the database gives the same result key as before

        An alias that is already one complete delimited identifier for the database (see
        @ref getDelimitedAliasName()), such as \c "\"a-b\"" (issue #2163), is returned as given, after its name is
        checked as any other alias, so that it names the same result key as before (\c a-b), and is not quoted again

        @param alias the alias, as for @ref SqlUtil::cop_as() "cop_as()"

        @return the alias as an SQL identifier

        @throw IDENTIFIER-ERROR the alias cannot be an identifier on the database

        @since SqlUtil 3.11.0
    */
    string getAliasSqlName(string alias) {
        *string name = getDelimitedAliasName(alias);
        if (exists name) {
            # the name in the delimiters must be a valid identifier for the database, as any other alias
            getColumnSqlName(name);
            return alias;
        }
        return getColumnSqlName(alias);
    }

    #! returns the name in an alias given as one complete delimited identifier for the database, or @ref nothing
    /** By default an identifier in double quotes, in which each double quote is doubled, as standard SQL delimits an
        identifier, is recognized; a driver whose database delimits identifiers in other ways (such as backticks or
        brackets) overrides this method

        @par Example:
        @code{.py}
# returns "a-b"
*string name = table.getDelimitedAliasName("\"a-b\"");
        @endcode

        @param alias the alias, as for @ref SqlUtil::cop_as() "cop_as()"

        @return the name that the delimited identifier gives, which is the key of the result that the alias names,
        with each doubled delimiter in it given once; @ref nothing if the alias is not one complete delimited
        identifier

        @since SqlUtil 3.11.0
    */
    *string getDelimitedAliasName(string alias) {
        return AbstractTable::getDelimitedName(alias, "\"", "\"");
    }

    #! returns the name given by an identifier in the given delimiters, or @ref nothing
    /** @param id the identifier
        @param open the opening delimiter, such as \c "\"", \c "`" or \c "["
        @param close the closing delimiter, such as \c "\"", \c "`" or \c "]", which is doubled in the
        identifier for each occurrence in the name

        @return the name, with each doubled closing delimiter given once; @ref nothing if @a id is not one complete
        non-empty identifier in the delimiters

        @since SqlUtil 3.11.0
    */
    static *string getDelimitedName(string id, string open, string close) {
        if (id.size() < 3 || id.substr(0, 1) != open || id.substr(-1) != close) {
            return;
        }
        string body = id.substr(1, -1);
        # every closing delimiter in the name must be doubled, or the identifier ends before the end of the alias
        string single = replace(body, close + close, "");
        if (single.find(close) >= 0) {
            return;
        }
        return replace(body, close + close, close);
    }

    #! returns a list of column names for use in SQL strings
    /** @param cols the names of the columns

        @return the names of the columns as SQL identifiers as @ref getColumnSqlName() returns them

        @throw IDENTIFIER-ERROR a name cannot be an identifier on the database

        @since SqlUtil 3.11.0 a name that is not an ordinary name is quoted and escaped; before, only a reserved word
        was quoted, and any other name was returned as given
    */
    list<auto> getColumnSqlNames(softlist cols) {
        return map getSqlIdentifier($1), cols;
    }

    #! returns @ref True if the DB treats empty strings as @ref NULL, @ref False if not; by default this method returns @ref False
    /** @since SqlUtil 1.3
    */
    bool bindEmptyStringsAsNull() {
        return False;
    }

    #! returns a record description for the table
    /** @return the record type for the table

        @since SqlUtil 1.6
    */
    *hash<string, AbstractDataField> getRecordType() {
        return map {
            $1.name.lwr(): getColumnDataField($1),
        }, describeIntern().iterator();
    }

    #! returns a field object for the given column
    /** @param column_name the column name
        @param options data type options
        @param append_desc an optional string to append to the field's description

        @return a field object for the given column

        @throw COLUMN-ERROR unknown column

        @since SqlUtil 1.6
    */
    AbstractDataField getColumnDataField(string column_name, *hash<auto> options, *string append_desc) {
        *Columns columns = describeIntern();
        # a column that is not valid in its encoding is unknown: a UTF-16 one raised ENCODING-CONVERSION-ERROR in the
        # lookup (qore#9006)
        *AbstractColumn column = DataProvider::AbstractDataProvider::isEncodingInvalid(column_name)
            ? NOTHING
            : columns{column_name};
        if (!column) {
            throw "COLUMN-ERROR", sprintf("column %s is unknown; valid columns: %y",
                DataProvider::AbstractDataProvider::getErrorName(column_name), columns.keys());
        }
        return getColumnDataField(column, options, append_desc);
    }

    #! returns a field object for the given column
    /** @param column the column
        @param options data type options
        @param append_desc an optional string to append to the field's description

        @return a field object for the given column

        @since SqlUtil 1.6
    */
    AbstractDataField getColumnDataField(AbstractColumn column, *hash<SqlUtilDataTypeOptionInfo> options, *string append_desc) {
        AbstractDataProviderType type = getDbType(column, options);

        string desc = column.getNativeTypeString();
        if (!column.nullable) {
            desc += " NOT NULL";
        }
        if (column.comment) {
            desc += "; " + column.comment;
        }
        if (append_desc) {
            desc += "; " + append_desc;
        }

        # the value of the default, not its SQL text; the database evaluates a default that is an expression
        return new SqlUtilColumnField(column.name.lwr(), desc, type, column.getDefaultLiteral());
    }

    #! returns the data type for the given column
    /** @param column_name the column name
        @param options data type options

        @return the data type for the given column

        @throw COLUMN-ERROR unknown column

        @since SqlUtil 1.6
    */
    AbstractDataProviderType getColumnDataType(string column_name, *hash<SqlUtilDataTypeOptionInfo> options) {
        *Columns columns = describeIntern();
        # a column that is not valid in its encoding is unknown: a UTF-16 one raised ENCODING-CONVERSION-ERROR in the
        # lookup (qore#9006)
        *AbstractColumn column = DataProvider::AbstractDataProvider::isEncodingInvalid(column_name)
            ? NOTHING
            : columns{column_name};
        if (!column) {
            throw "COLUMN-ERROR", sprintf("column %s is unknown; valid columns: %y",
                DataProvider::AbstractDataProvider::getErrorName(column_name), columns.keys());
        }

        return getDbType(column, options);
    }

    #! returns the DB type for the given column type
    /** @since SqlUtil 1.6
    */
    AbstractDataProviderType getDbType(AbstractColumn column, *hash<SqlUtilDataTypeOptionInfo> options) {
        string name = column.native_type;
        if (column.size) {
            name += column.scale ? sprintf("(%d,%d)", column.size, column.scale) : sprintf("(%d)", column.size);
        }

        return getDbType(name, column.qore_type, exists column.def_val ? True : column.nullable,
            column.size ? column.size : -1, options);
    }

    #! returns the DB type for the given column type
    /** @since SqlUtil 1.6
    */
    AbstractDataProviderType getDbType(string native_type, *string qore_type, bool nullable, int max_size = -1,
            *hash<SqlUtilDataTypeOptionInfo> options) {
        # the type is new and belongs to the caller: for the tenant of an isolation domain that called this module's
        # code, in a tenant build scope, so that the tenant owns it and its constructor can set its options, also for
        # a table that the host lent (qore#9189)
        if (!SandboxManager::isSandboxed()) {
            return getDbTypeIntern(native_type, qore_type, nullable, max_size, options);
        }
        return AbstractDataProviderType::runTenantTypeBuild(AbstractDataProviderType sub () {
            return getDbTypeIntern(native_type, qore_type, nullable, max_size, options);
        });
    }

    private:internal AbstractDataProviderType getDbTypeIntern(string native_type, *string qore_type, bool nullable,
            int max_size, *hash<SqlUtilDataTypeOptionInfo> options) {
        hash<auto> type_options;
        if (nullable && options.mandatory) {
            nullable = False;
        }
        if (nullable && native_type[0] != "*") {
            native_type = "*" + native_type;
        }
        if (options.maxlen && (max_size < 0 || max_size > options.maxlen)) {
            type_options."string.max_size_chars" = options.maxlen;
        }
        if (!qore_type) {
            qore_type = getTypeMapImpl(){native_type};
            if (!qore_type) {
                return new SqlUtilDbSpecificDataType(native_type, nullable, type_options);
            }
        }
        switch (qore_type) {
            case "number":
                return getNumericType(native_type, nullable, {"number.format": options.number_format});

            case "integer":
                return new SqlUtilIntType(native_type, nullable, {"number.format": options.number_format});

            case "float":
                return new SqlUtilFloatType(native_type, nullable, {"number.format": options.number_format});

            case "date":
                type_options = {
                    "date.format": options.date_format,
                    "date.output_timezone": options.db_timezone,
                    "date.input_timezone": options.data_timezone,
                };
                return new SqlUtilDateType(native_type, nullable, type_options);

            case "string": {
                if (max_size > 0 && !type_options."string.max_size_chars") {
                    type_options."string.max_size_chars" = max_size;
                }
                return new SqlUtilStringType(native_type, nullable, type_options);
            }

            default:
                return new SqlUtilColumnDataType(native_type, (nullable ? "*" : "") + qore_type, type_options);
        }
    }

    #! returns the type for number / numeric columns for the database so that data conversions can be handled properly
    /** @since SqlUtil 1.6
    */
    AbstractDataProviderType getNumericType(string type_name, bool nullable, *hash<auto> options) {
        return getNumericTypeImpl(type_name, nullable, options);
    }

    #! get DB-specific savepoint helper
    /** @param savepoint the savepoint string, if not given a unique savepoint string will be generated

        @since SqlUtil 1.6
    */
    AbstractSavepointHelper getSavepointHelper(*string savepoint) {
        return getSavepointHelperImpl(savepoint);
    }

    #! Returns the expression map for this database server
    /** override in subclasses to return driver-specific options

        @since SqlUtil 1.8
    */
    hash<auto> getExpressionMap() {
        return DefaultExpressionMap;
    }

    #! returns the "where" operator map for this object
    /** override in subclasses to return driver-specific options
    */
    hash<auto> getWhereOperatorMap() {
        return DefaultOpMap;
    }

    #! returns @ref True "True" if the underlying DB driver supports bulk DML operations
    abstract bool hasArrayBind();

    #! returns @ref True "True" if the underlying DB driver supports native bulk loading
    /** Native bulk loading is distinct from array binding and is never selected automatically by
        SqlUtil.  BulkSqlUtil uses this capability only when requested for a BulkInsertOperation.

        @since %SqlUtil 3.2.0
    */
    bool hasBulkLoad() {
        return (ds.getCapabilities() & DBI_CAP_HAS_BULK_LOAD) != 0;
    }

    #! starts a driver-native bulk-load operation for this table
    /** @param data the first hash-of-columns block; only its ordered keys are used
        @param options optional driver-specific native bulk-load options
        @return @ref True if the driver started the operation; @ref False if it is dynamically unavailable

        @since %SqlUtil 3.2.0
    */
    bool bulkLoadBegin(hash<auto> data, *hash<auto> options) {
        if (!columns) {
            describeIntern();
        }
        return ds.bulkLoadBegin(getSqlName(), cast<list<string>>(getColumnSqlNames(keys data)), options);
    }

    #! sends one hash-of-columns block through an active driver-native bulk-load operation
    /** @param data the row block

        @since %SqlUtil 3.2.0
    */
    bulkLoadRows(hash<auto> data) {
        ds.bulkLoadRows(data);
    }

    #! ends an active driver-native bulk-load operation
    /** @param success @ref True "True" to finish normally; @ref False "False" to abort

        @since %SqlUtil 3.2.0
    */
    bulkLoadEnd(bool success) {
        ds.bulkLoadEnd(success);
    }

    #! transforms bind arguments for bulk DML operations
    /** Override in subclasses to apply driver-specific transformations to bind values
        before they are passed to a prepared statement for bulk execution.

        The default implementation returns the hash values unchanged.

        @param data the hash of column data (column name → values; lists for array columns, scalars for constants)
        @return the transformed bind arguments as a flat list

        @since %Qore 3.0
    */
    list<auto> transformBulkBindArgs(hash<auto> data) {
        return data.values();
    }

    #! Returns the values of a row as they are bound, in the order of the row's columns
    /** Inserts, updates and upserts bind the values of their rows through this method, and a comparison by key does so
        too.  The default implementation returns the values unchanged; a driver that has to be told the type of a value
        for some columns overrides it together with @ref hasTypedBinds() (ex: a date for a \c datetimeoffset column
        with the \c freetds driver)

        @param row the values by the names of their columns; a list for a column has the values of several rows

        @return the values to bind

        @since %SqlUtil 3.35
    */
    list<auto> getRowBindArgs(hash<auto> row) {
        return row.values();
    }

    #! Returns @ref True "True" if @ref getRowBindArgs() can return other values than those of the row
    /** An upsert asks once for its closure and then binds the values of each row directly if this method returns
        @ref False "False", as the default implementation does.  A driver that overrides @ref getRowBindArgs() overrides
        this method, too

        @since %SqlUtil 3.35
    */
    private bool hasTypedBinds() {
        return False;
    }

    #! Returns an expression with its values as they are bound
    /** The default implementation returns the expression unchanged; a driver that has to be told the type of a value
        that is compared with some columns overrides it, see @ref getRowBindArgs()

        @param info the query information
        @param exp the expression, whose arguments have been checked

        @return the expression that the SQL is made from

        @since %SqlUtil 3.35
    */
    private hash<DataProviderExpression> getBindExpressionImpl(hash<QueryInfo> info,
            hash<DataProviderExpression> exp) {
        return exp;
    }

    #! returns the table options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getTableOptions() {
        return TableOptions;
    }

    #! return the foreign constraint options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getForeignConstraintOptions() {
        return ForeignConstraintOptions;
    }

    #! returns the constraint options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getConstraintOptions() {
        return ConstraintOptions;
    }

    #! returns the cache options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getCacheOptions() {
        return CacheOptions;
    }

    #! returns the table creation options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getTableCreationOptions() {
        return TableCreationOptions;
    }

    #! returns the align table options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getAlignTableOptions() {
        return AlignTableOptions;
    }

    # PostgreSQL exposes the full CHECK clause in a catalog constraint's src, but a table description
    # supplies only the predicate. Keep the existing comparison for constraints supplied through other APIs.
    private bool constraintsEqualForAlignment(AbstractConstraint desired, AbstractConstraint live, bool checks) {
        if (checks && desired instanceof AbstractCheckConstraint && live instanceof AbstractCheckConstraint) {
            return cast<AbstractCheckConstraint>(desired).getDescriptionExpression()
                == cast<AbstractCheckConstraint>(live).getDescriptionExpression();
        }
        return desired.equal(live);
    }

    private bool supportsCheckDescriptionsImpl() {
        return False;
    }

    #! returns the table description hash<auto> options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getTableDescriptionHashOptions() {
        return TableDescriptionHashOptions;
    }

    #! returns the column options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getColumnOptions() {
        return ColumnOptions;
    }

    #! returns the column description options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getColumnDescOptions() {
        return ColumnDescOptions;
    }

    #! returns the table column description options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getTableColumnDescOptions() {
        return getColumnDescOptions() + AdditionalColumnDescOptions;
    }

    #! returns the index options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getIndexOptions() {
        return IndexOptions;
    }

    #! returns the trigger options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getTriggerOptions() {
        return TriggerOptions;
    }

    #! returns the select options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getSelectOptions() {
        return SelectOptions;
    }

    #! returns the upsert options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getUpsertOptions() {
        return UpsertOptions;
    }

    #! returns the insert options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getInsertOptions() {
        return InsertOptions;
    }

    #! returns the create-as-select options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getCreateAsSelectOptions() {
        return CreateAsSelectOptions;
    }

    #! returns the table drop options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getDropTableOptions() {
        return DropTableOptions;
    }

    #! returns the table statistics preference options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getStatsPreferencesOptions() {
        return StatsPreferencesOptions;
    }

    #! returns the insert from iterator options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getInsertFromIteratorOptions() {
        return InsertFromIteratorOptions;
    }

    #! returns the sql data operation callback options for this driver
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getSqlDataCallbackOptions() {
        return SqlDataCallbackOptions;
    }

    #! returns the column operator map for this object
    /** subclasses should to implement getColumnOperatorMapImpl() to return driver-specific options
    */
    private hash<auto> getColumnOperatorMap() {
        return DefaultCopMap + getColumnOperatorMapImpl() + m_customCopMap;
    }

    #! Reimplement in subclasses to provide driver specific column operators
    private *hash<auto> getColumnOperatorMapImpl() {
    }

    #! register custom user column operator for this table object
    /** This method allows to register custom operators for select
        statements.

        @param name a string with operator name. It has to be unique in the driver
        @param operator an operator has as expected by @ref SqlUtil::make_cop() function; with a \c "withcolumn" key
        set to @ref True "True", the \c "code" closure is called with two more arguments: the
        @ref SqlUtil::QueryInfo "QueryInfo" hash of the query, and the column designator of the operator as it is
        given (a column name, with a table alias for a column of a joined table, or a column operator hash), so that
        it can use the type of the column (since %SqlUtil 3.11.0)

        @throw CUSTOM-OPERATOR-ERROR in case when user tries to register
                already existing operator with \c name or if the \c operator
                hash does not contain \c "code" key/value.

        @code{.py}
# t is a AbstractTable/Table object
# custom operator hash: the argument is a string that is given to the code as an SQL literal ("sqlvalue"), so the
# code writes it as it is; a value from outside the program is never written into the SQL in quotes of its own
hash<auto> to_char = {
    "arg": Type::String,
    "sqlvalue": True,
    "code": string sub (string cve, string arg) {
        return sprintf("to_char(%s, %s)", cve, arg);
    },
};
# operator registration
t.addCustomCopOperator("to_char", to_char);
# example usage
hash<auto> sh = (
"columns" : cop_as(SqlUtil::make_cop("to_char", "d", "yyyymmddhh24miss"), "string_fmt_date"),
"limit" : 1,
);
# output
string sql;
on_exit printf("SQL> %s\n", sql);
*list<auto> res = t.selectRows(sh, \sql);
# result (from Oracle)
# list: (1 element)
#  [0]=hash: (3 members)
#    string_fmt_date : "20171020071854"
# SQL> select to_char(d, 'yyyymmddhh24miss') as string_fmt_date from test_schema.t
        @endcode
    */
    addCustomCopOperator(string name, hash<auto> operator) {
        # the method takes SQL text from the caller (a column operator whose code gives SQL that is written into the
        # queries of this table), which runs on the connection: code restricted from database access calls it only on an
        # object that it created, as for tryExecRaw(); the check is in this method itself, as it reads the frame of the
        # method that calls it
        *int owner = getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, ds, SandboxManager::getImmediateCaller(),
                "the code of a column operator");
        }
        hash<auto> ops = getColumnOperatorMap();
        if (ops.hasKey(name)) {
            throw "CUSTOM-OPERATOR-ERROR", sprintf("Operator '%s' is already registered as: %y", name, ops{name});
        }

        # input hash validations
        if (!operator.hasKey("code")) {
            throw "CUSTOM-OPERATOR-ERROR", "Operator hash must contain key 'code'";
        } else if (!operator."code".callp()) {
            throw "CUSTOM-OPERATOR-ERROR", sprintf("Operator hash must contain key 'code' with a callable value; got "
                "type: %s", operator."code".type());
        }

        m_customCopMap{name} = operator;
    }

    #! Returns True if the exception was raised because of a duplicate row / key error
    /** @since SqlUtil 1.7.3
    */
    bool isDuplicateRowError(hash<ExceptionInfo> ex) {
        return isDuplicateRowErrorImpl(ex);
    }

    #! returns the insert operator map for this object
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getInsertOperatorMap() {
        return DefaultIopMap;
    }

    #! returns the update operator map for this object
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getUpdateOperatorMap() {
        hash<auto> uom = getRawUpdateOperatorMap();
        return getColumnOperatorMap().(uom.keys())
            + (map {$1.key: $1.value}, uom.pairIterator(), $1.value.typeCode() == NT_HASH);
    }

    #! returns the raw (default) update operator map for this object
    /** override in subclasses to return driver-specific options
    */
    private hash<auto> getRawUpdateOperatorMap() {
        return DefaultUopMap;
    }

    #! returns a hash of valid pseudocolumns
    /** override in subclasses to return driver-specific pseudocolumns; by default this method returns @ref nothing
    */
    private *hash<auto> getPseudoColumnHash() {
    }

    private string getCreateTableSqlUnlocked(*hash<auto> opt) {
        getColumnsUnlocked();
        return AbstractDatabase::doCallback(opt, getCreateTableSqlImpl(opt), AbstractDatabase::AC_Create, "table", name);
    }

    private string getCreateAsSelectSqlIntern(AbstractTable source, *hash<auto> select_hash,
            reference<list<auto>> args, *hash<auto> opt) {
        if (inDb) {
            throw "CREATE-TABLE-ERROR", sprintf("%s has already been read from or created in the database",
                getDesc());
        }
        validateOptionsIntern("OPTION-ERROR", getCreateAsSelectOptions(), \opt);

        # a database whose create-as-select is a select into gets the select with the table in its into clause
        hash<auto> select_parts = getSetOperationSelectSqlParts(source, select_hash, \args, opt,
            "create-as-select", getCreateAsSelectIntoNameImpl(opt));
        # issue #6495: a recursive query is placed in the statement as the database needs it
        string create_sql = select_parts.rq
            ? getRecursiveCreateAsSelectSqlImpl(select_parts.with_sql, select_parts.select_sql, select_parts.rq,
                opt)
            : getCreateAsSelectSqlImpl(select_parts.select_sql, opt);
        # issue #6495: a database that does not bind values in a create-as-select gets them in the SQL
        if (args && !createAsSelectBindsValuesImpl()) {
            create_sql = inlineBindValues(create_sql, \args);
        }
        string sql = AbstractDatabase::doCallback(opt, create_sql, AbstractDatabase::AC_Create, "table", name);
        if (opt.sqlarg_callback) {
            opt.sqlarg_callback(sql, args);
        }
        return sql;
    }

    #! Returns the SQL of the select of an insert-select or a create-as-select
    /** @return a hash with a \c select_sql key giving the SQL of the select, or, for a recursive query (issue #6495),
        the parts of its SQL as getRecursiveSelectSqlPartsIntern() gives them
    */
    private hash<auto> getSetOperationSelectSqlParts(AbstractTable source, *hash<auto> select_hash,
            reference<list<auto>> args, *hash<auto> opt, string operation, *string into) {
        # the policy of the caller for a table object (qore#8947)
        getSubtableFromObject(source);
        validateSetOperationDatasource(source, operation);

        source.validateOptionsIntern("OPTION-ERROR", source.getSelectOptions(), \select_hash);
        args = ();
        if (exists select_hash.recursive) {
            return source.getRecursiveSelectSqlParts(select_hash, \args, opt, into);
        }
        return {"select_sql": source.getSelectSqlStringIntern(select_hash, \args, opt, into)};
    }

    #! Returns the parts of the SQL of a recursive query, after retrieving the table's column information
    private hash<auto> getRecursiveSelectSqlParts(hash<auto> qh, reference<list<auto>> args, *hash<auto> opt,
            *string into) {
        if (!columns) {
            l.lock();
            on_exit l.unlock();
            getColumnsUnlocked();
        }
        return getRecursiveSelectSqlPartsIntern(qh, \args, opt, into);
    }

    #! Returns @ref True if the database binds values in a create-as-select statement
    /** A driver whose database refuses bind values in a create-as-select, which is a DDL statement, returns
        @ref False and implements getCreateAsSelectInlineValueImpl(): the values are then given in the SQL of the
        statement, so they appear in its text (in the SQL that the create-as-select methods return, in callbacks,
        in logs and in the database's statement cache)

        @since %SqlUtil 3.11.0
    */
    private bool createAsSelectBindsValuesImpl() {
        return True;
    }

    #! Returns the SQL literal of a value of a create-as-select of a database that does not bind values in it
    /** Called only when createAsSelectBindsValuesImpl() returns @ref False; a driver that returns @ref False gives a
        literal that cannot change the statement for any value (as \c OracleTable::getInlineSqlValue() in the
        \c OracleSqlUtilBase module does), and raises \c VALUE-ERROR for a value that it cannot give exactly

        @param v the value

        @return the SQL literal of the value

        @throw VALUE-ERROR the value cannot be given in the SQL

        @since %SqlUtil 3.11.0
    */
    private string getCreateAsSelectInlineValueImpl(auto v) {
        throw "VALUE-ERROR", sprintf("%s: the %s driver cannot give the values of a create-as-select in its SQL",
            getDesc(), ds.getDriverName());
    }

    #! Replaces the \c %v bind placeholders of an SQL statement with the literals of the values
    /** The placeholders in quoted strings and identifiers and in comments (such as the text of the \c "comment" and
        \c "hint" select options) are not replaced; SQL with an unterminated quoted string, identifier or comment, or
        with an Oracle alternative quoting literal (<tt>q'[...]'</tt>), which SqlUtil does not give, is refused

        @param sql the SQL with \c %v placeholders
        @param args the bind values, in the order of the placeholders; empty on return

        @return the SQL with the literals of the values (see getCreateAsSelectInlineValueImpl())

        @throw VALUE-ERROR a value cannot be given in SQL, the SQL cannot be read, or the placeholders and the values
        do not match
    */
    private string inlineBindValues(string sql, reference<list<auto>> args) {
        # the SQL as tokens: quoted strings and identifiers (a doubled quote is part of them), comments,
        # placeholders, and the text between them; the text stops before a character that can start another token
        *list<string> tokens = regex_extract(sql, "('(?:[^']|'')*'|\"(?:[^\"]|\"\")*\"|/\\*(?:[^*]|\\*(?!/))*\\*/"
            "|--[^\\r\\n]*|%v|[^'\"%/\\-]+|[%/\\-])", Qore::RE_Global);
        if (!tokens || (foldl $1 + $2, tokens) != sql) {
            throw "VALUE-ERROR", sprintf("%s: the values cannot be given in the SQL, which has an unterminated quoted "
                "string, identifier or comment", getDesc());
        }
        string rv;
        int arg = 0;
        *string prev;
        foreach string token in (tokens) {
            # an Oracle alternative quoting literal (q'[...]'), whose text can have quotes
            if (token[0] == "'" && prev =~ /(^|[^A-Za-z0-9_$#])[nN]?[qQ]$/) {
                throw "VALUE-ERROR", sprintf("%s: the values cannot be given in SQL with an alternative quoting "
                    "literal", getDesc());
            }
            # the start of a comment that does not end
            if (prev == "/" && token[0] == "*") {
                throw "VALUE-ERROR", sprintf("%s: the values cannot be given in the SQL, which has an unterminated "
                    "comment", getDesc());
            }
            prev = token;
            if (token == "%v") {
                if (arg == args.size()) {
                    throw "VALUE-ERROR", sprintf("%s: the SQL has more bind placeholders than the %d value(s) given",
                        getDesc(), args.size());
                }
                rv += getCreateAsSelectInlineValueImpl(args[arg++]);
            } else {
                rv += token;
            }
        }
        if (arg != args.size()) {
            throw "VALUE-ERROR", sprintf("%s: the SQL has %d bind placeholder(s) for %d values", getDesc(), arg,
                args.size());
        }
        args = ();
        return rv;
    }

    private validateSetOperationDatasource(AbstractTable source, string operation) {
        if (!source.usesDatasource(ds)) {
            throw "DATASOURCE-ERROR", sprintf("%s: %s source %s must use the same AbstractDatasource object as "
                "the target", getDesc(), operation, source.getDesc());
        }
    }

    private *list<auto> getCreateIndexesSqlUnlocked(*hash<auto> opt, bool cache = True) {
        if (cache)
            getIndexesUnlocked();
        if (!indexes)
            return;

        return map AbstractDatabase::doCallback(opt, $1.getCreateSql(getSqlTableName(), opt), AbstractDatabase::AC_Add, "index", $1.name, name), indexes.iterator();
    }

    private *string getCreatePrimaryKeySqlUnlocked(*hash<auto> opt, bool cache = True) {
        if (cache)
            getPrimaryKeyUnlocked();
        if (primaryKey.empty())
            return;
        return AbstractDatabase::doCallback(opt, primaryKey.getCreateSql(getSqlTableName(), opt), AbstractDatabase::AC_Add, "primary key", primaryKey.getName(), name);
    }

    private *list<auto> getCreateConstraintsSqlUnlocked(*hash<auto> opt, bool cache = True) {
        if (cache)
            getConstraintsUnlocked();
        if (constraints.empty())
            return;
        bool ix = uniqueIndexCreatesConstraintImpl();
        return map AbstractDatabase::doCallback(opt, $1.getCreateSql(getSqlTableName(), opt), AbstractDatabase::AC_Add, "constraint", $1.getName(), name), constraints.iterator(), !ix || !$1.getIndex();
    }

    private *list<auto> getCreateForeignConstraintsSqlUnlocked(*hash<auto> opt, bool cache = True) {
        if (cache)
            getForeignConstraintsUnlocked(opt);
        if (foreignConstraints.empty())
            return;
        list<auto> l = ();
        foreach AbstractForeignConstraint fk in (foreignConstraints.iterator()) {
            # in a schema alignment, a foreign constraint is added after the table that it references is aligned
            if (opt.foreign_constraint_alignment && opt.foreign_constraint_alignment.deferAdd(self, name, fk)) {
                continue;
            }
            l += AbstractDatabase::doCallback(opt, fk.getCreateSql(getSqlTableName(), opt), AbstractDatabase::AC_Add,
                "foreign constraint", fk.getName(), name);
        }
        return l;
    }

    private *list<auto> getCreateMiscSqlUnlocked(*hash<auto> opt, bool cache = True) {
        return getCreateMiscSqlImpl(opt, cache);
    }

    private *list<auto> getCreateTriggersSqlUnlocked(*hash<auto> opt, bool cache = True) {
        if (cache)
            getTriggersUnlocked();
        if (triggers.empty())
            return;

        list<auto> l = ();
        map l += AbstractDatabase::doCallback(opt, $1.getCreateSql(getSqlTableName(), opt), AbstractDatabase::AC_Add, "trigger", $1.name, name), triggers.iterator();
        return l;
    }

    private *list<auto> getCreatePartitionsSqlUnlocked(*hash<auto> opt, bool cache = True) {
        if (cache) {
            getPartitionStrategyUnlocked();
            getPartitionsUnlocked();
        }
        if (createPartitionsInCreateTableImpl()) {
            return;
        }
        if (!partitionStrategy || partitions.empty()) {
            return;
        }

        list<auto> l = ();
        foreach hash<PartitionInfo> pi in (partitions.iterator()) {
            l += AbstractDatabase::doCallback(opt, getAddPartitionSqlImpl(pi, opt), AbstractDatabase::AC_Add,
                "partition", pi.name, name);
        }
        return l;
    }

    #! returns the options in a hash that takes values of any type
    /** An option hash given as a hash literal is typed by its values: <tt>{"omit": "indexes"}</tt> is a
        <tt>hash<string, string></tt>, so a value of another type, such as the hash of omissions or a flag, cannot be
        set in it.  A method that sets values in the options it is given sets them in the hash this returns.

        @param opt the options as they are given

        @return the options in a <tt>hash<auto></tt>, or @ref nothing if none are given

        @since %SqlUtil 3.11.0
    */
    private static *hash<auto> getAnyValueOptions(*hash<auto> opt) {
        return exists opt ? {} + opt : NOTHING;
    }

    private list<auto> getCreateSqlUnlocked(*hash<auto> opt, bool cache = True) {
        # make sure driver options take precedence over generic options
        if (opt) {
            AbstractDatabase::checkDriverOptions(\opt, getDriverOptionKeys());
        }

        # mark in options that the entire table is being created
        opt.create_table_all = True;
        if (createPartitionsInCreateTableImpl()) {
            getPartitionStrategyUnlocked();
            getPartitionsUnlocked();
        }
        prepareCreateSqlOptionsImpl(\opt);
        list<auto> l += getCreateTableSqlUnlocked(opt);
        *list tl;
        tl = getCreatePartitionsSqlUnlocked(opt, cache); if (tl) l += tl;
        if (!opt.omit.indexes) {
            tl = getCreateIndexesSqlUnlocked(opt, cache);
            if (tl) l += tl;
        }
        *string sql = getCreatePrimaryKeySqlUnlocked(opt, cache); if (sql) l += sql;

        if (!opt.omit.foreign_constraints) {
            tl = getCreateForeignConstraintsSqlUnlocked(opt, cache);
            if (tl) l += tl;
        }
        tl = getCreateConstraintsSqlUnlocked(opt, cache); if (tl) l += tl;
        tl = getCreateMiscSqlUnlocked(opt, cache); if (tl) l += tl;
        # issue #1483: the comment of the table
        tl = getCreateTableCommentSqlUnlocked(opt); if (tl) l += tl;
        if (!opt.omit.triggers) {
            tl = getCreateTriggersSqlUnlocked(opt, cache);
            if (tl) l += tl;
        }

        return l;
    }

    private cacheUnlocked(*hash<auto> opt) {
        getColumnsUnlocked();
        getPrimaryKeyUnlocked();
        getIndexesUnlocked();
        getForeignConstraintsUnlocked(opt);
        getConstraintsUnlocked();
        getTriggersUnlocked();
        getPartitionStrategyUnlocked();
        getPartitionsUnlocked();
    }

    private auto execData(*hash<auto> opt, string sql, *list<auto> args) {
        if (opt.sqlarg_callback)
            opt.sqlarg_callback(sql, args);
        return ds.vexec(sql, args);
    }

    private execData(AbstractSQLStatement stmt, *hash<auto> opt, *list<auto> args) {
        if (opt.sqlarg_callback)
            opt.sqlarg_callback(stmt.getSQL(), args);
        on_error rethrow $1.err, getErrorTextWithSql($1, stmt.getSQL());
        stmt.execArgs(args);
    }

    #! Returns the text of an error of a statement with the statement, for the person who debugs it
    /** An error whose argument has a true \c hide_sql key keeps its text: the datasource that raised it conceals what
        the database is asked from the caller.

        @param ex the error
        @param sql the statement
        @param args the statement's arguments, if they are to be shown
    */
    private static string getErrorTextWithSql(hash<ExceptionInfo> ex, *string sql, *list<auto> args) {
        if (ex.arg.typeCode() == NT_HASH && ({} + ex.arg).hide_sql === True) {
            return ex.desc;
        }
        return exists args
            # the values are described if they are not valid in their encoding (qore#9006)
            ? sprintf("%s (SQL: %s args: %s)", ex.desc, sql, DataProvider::AbstractDataProvider::getErrorValue(args))
            : sprintf("%s (SQL: %s)", ex.desc, sql);
    }

    #! returns the driver's AbstractTable object for the given table
    /** @param nds the datasource of the table
        @param nname the name of the table
        @param opts @ref SqlUtil::AbstractTable::TableOptions; besides them, the internal option \c template, a
        @ref SqlUtil::Tables "Tables" object, is given by the code that builds a template table from a description
        (the @ref SqlUtil::Table "Table" constructor with a description,
        @ref SqlUtil::AbstractDatabase::makeTable() "AbstractDatabase::makeTable()" and
        @ref SqlUtil::Tables::populate() "Tables::populate()"): the table describes a table to create or align,
        not an existing one, so a driver reads nothing from the catalog for it but values of the connection, which it
        reads once for the cache with @ref SqlUtil::Tables::getConnectionValue() "Tables::getConnectionValue()";
        the option is not validated and not kept by the table; the internal option \c caller_datasource
        (@ref bool_type "bool") is given by the code that creates a table with a datasource that the calling code gave
        it (the @ref SqlUtil::Table "Table" constructor with a description,
        @ref SqlUtil::AbstractDatabase::makeTable() "AbstractDatabase::makeTable()", the methods of
        @ref SqlUtil::Tables "Tables" that take a datasource and the schema alignment of
        @ref SqlUtil::AbstractDatabase::getAlignSql() "AbstractDatabase::getAlignSql()"): for code without access of
        its own to the application's data, the table caches of the foreign constraints of the table then get their
        target tables for the code of the Program that created the table, and for no other code (see
        @ref sqlutil_sandbox_table_names); it is not passed to the driver; the internal option \c datasource_of
        (an @ref SqlUtil::AbstractSqlUtilBase "AbstractSqlUtilBase" object of the connection) is given by the code that
        creates a table on the connection of another object (a database object, a table): the table belongs to that
        object's owner (see @ref SqlUtil::AbstractSqlUtilBase::getDatasourceOwner() "getDatasourceOwner()") from its
        creation; it is not passed to the driver.  These options are for the library: an application does not give
        them

        @throw TABLE-ERROR the object of the internal option \c datasource_of is not of the connection

        @throw TABLE-DRIVER-ERROR no driver module could be loaded for the datasource, or it raised an error
    */
    static AbstractTable getTable(AbstractDatasource nds, string nname, *hash<auto> opts) {
        # the internal options are for this method only and are not passed to the driver
        *AbstractSqlUtilBase owner_src;
        bool given_ds;
        if (opts) {
            # the internal option "datasource_of" (qore#8977): a table that is created on the connection of another
            # object belongs to that object's owner from its creation, before it is put in a table cache or reaches
            # any other code (such as a callback of a schema alignment); it is taken only from an object of the
            # connection, so it gives no code an object of a connection that it could not take from that object
            if (exists opts.datasource_of) {
                owner_src = remove opts.datasource_of;
                if (!owner_src.usesDatasource(nds)) {
                    throw "TABLE-ERROR", sprintf("the internal option \"datasource_of\" gives an object of another "
                        "connection than the table %y", nname);
                }
            }
            # the internal option "caller_datasource" (qore#8947): an object that is created for code without access
            # of its own to the application's data with a datasource that it gave records the Program of that code
            # (see the member caller_datasource_pgm)
            if (exists opts.caller_datasource) {
                given_ds = (remove opts.caller_datasource).toBool();
            }
        }

        # try to get AbstractTable object; when "datasource_of" names a source object, create the table in that
        # object's method context so a table derived from a lent object inherits lent_state from construction time
        # (qore#8774)
        AbstractTable t;
        if (owner_src) {
            t = AbstractSqlUtilBase::createTableFromSource(owner_src, nds, nname, opts);
            t.takeDatasourceOwnerOf(owner_src);
        } else {
            string drv;
            string mn = AbstractDatabase::loadModule(nds, \drv);
            try {
                t = call_function(mn + "::" + "get_table", nds, nname, opts);
            } catch (hash<ExceptionInfo> ex) {
                rethrow "TABLE-DRIVER-ERROR", sprintf("%s: error retrieving AbstractTable object for driver %y: %s: %s",
                    get_ex_pos(ex), drv, ex.err, ex.desc);
            }
        }
        if (given_ds && t.created_for_confined) {
            t.caller_datasource_pgm = SandboxManager::getCallerProgramId();
        }
        return t;
    }

    #! Returns an AbstractTable object for a table in the database that the given connection string names
    /** @param dsstr the datasource connection string
        @param nname the name of the table
        @param opts the table options

        @note this variant is in the \c DATABASE @ref functional_domain_constants "functional domain": code that is
        restricted with @ref Qore::PO_NO_DATABASE "PO_NO_DATABASE" cannot call it, also not through other code
        (since SqlUtil 3.11.0)

        @throw PERMISSION-DENIED the calling code is restricted from the \c DATABASE domain (since SqlUtil 3.11.0)
    */
    static AbstractTable getTable(string dsstr, string nname, *hash<auto> opts) [dom=DATABASE] {
        check_caller_database();
        check_caller_raw_datasource();
        Datasource nds(dsstr);
        return AbstractTable::getTable(nds, nname, opts);
    }

    #! Returns an AbstractTable object for a table in the database that the given datasource configuration names
    /** @param dsh the datasource configuration
        @param nname the name of the table
        @param opts the table options

        @note this variant is in the \c DATABASE @ref functional_domain_constants "functional domain": code that is
        restricted with @ref Qore::PO_NO_DATABASE "PO_NO_DATABASE" cannot call it, also not through other code
        (since SqlUtil 3.11.0)

        @throw PERMISSION-DENIED the calling code is restricted from the \c DATABASE domain (since SqlUtil 3.11.0)
    */
    static AbstractTable getTable(hash<auto> dsh, string nname, *hash<auto> opts) [dom=DATABASE] {
        check_caller_database();
        check_caller_raw_datasource();
        Datasource nds(dsh);
        return AbstractTable::getTable(nds, nname, opts);
    }

    private getColumnsUnlocked() {
        if (columns) {
            prepareCatalogName();
            return;
        }
        if (manual) {
            columns @= new Columns();
            return;
        }
        columns @= describeImpl();
        inDb = True;
    }

    private getPrimaryKeyUnlocked() {
        if (primaryKey) {
            prepareCatalogName();
            return;
        }
        if (manual) {
            # A manually defined table may have no key and may not exist in the database. Return the driver's
            # empty key object as promised by getPrimaryKey(), without introspecting the database.
            primaryKey @= addPrimaryKeyImpl("", {}, NOTHING);
            return;
        }
        getColumnsUnlocked();
        primaryKey @= getPrimaryKeyImpl();

        # get indexes
        if (!manual && !indexes)
            indexes @= getIndexesImpl();

        # a key loaded from a database whose keys have indexes of their own that it does not list as indexes has no
        # other index (qore#9636)
        if (!primaryKey.empty() && !keysHaveUnlistedIndexesImpl())
            primaryKey.findMatchingIndex(indexes);

        inDb = True;
    }

    # also loads primary key and constraints (for unique constraints)
    private getIndexesUnlocked() {
        if (indexes)
            return;
        if (manual) {
            indexes @= new Indexes();
            return;
        }
        # make sure columns are loaded
        getColumnsUnlocked();
        if (!manual) {
            # make sure any primary key is loaded
            getPrimaryKeyUnlocked();
            # make sure constraints are also loaded
            getConstraintsUnlocked();
        }
        indexes @= getIndexesImpl();
        inDb = True;
    }

    private getForeignConstraintsUnlocked(*hash<auto> opt) {
        if (foreignConstraints) {
            return;
        }
        if (manual) {
            foreignConstraints @= new ForeignConstraints();
            return;
        }

        getColumnsUnlocked();
        ForeignConstraints fcs = getForeignConstraintsImpl(opt);
        # the targets that the table cache gets are under the policy of getSubtableFromString(), as in
        # getReferencedTableColumnsUnlocked() (qore#8947); they are checked before the constraints are stored, so that
        # a refusal leaves them undescribed and a later call is checked again
        if (opt.table_cache) {
            foreach AbstractForeignConstraint fk in (fcs.iterator()) {
                if (!opt.table_cache.hasKey(fk.target.table)) {
                    checkCallerTableCacheName(fk.target.table);
                } else {
                    # the constraints of the database are recorded in the cached target tables (qore#8947)
                    checkCallerMayChangeCachedTarget(opt.table_cache, fk.target.table, "getForeignConstraints", True);
                }
            }
        }
        foreignConstraints @= fcs;

        # update cached tables with foreign constraint source info
        if (opt.table_cache) {
            foreach AbstractForeignConstraint fk in (foreignConstraints.iterator()) {
                if (!opt.table_cache.hasKey(fk.target.table)) {
                    # see getReferencedTableColumnsUnlocked()
                    opt.table_cache.add(fk.target.table, newForeignConstraintTargetTable(fk.target.table));
                    #printf("ERROR: missing %y in table cache (adding fk %y to %y)\n", fk.target.table, fk.getName(),
                    #    getName());
                }
                recordSourceConstraint(opt.table_cache, fk, "getForeignConstraints", True);
            }
        }
        inDb = True;
    }

    private addSourceConstraint(string table_name, AbstractForeignConstraint fk) {
        bool lock = !l.lockOwner();
        if (lock) l.lock();
        on_exit if (lock) l.unlock();

        getAllConstraintsUnlocked();

        # find unique constraint with the given columns
        if (!primaryKey.empty() && primaryKey.matchKeys(fk.target.columns)) {
            primaryKey.addSourceConstraint(table_name, fk);
            return;
        }
        foreach AbstractConstraint c in (constraints.iterator()) {
            if (!(c instanceof AbstractUniqueConstraint))
                continue;
            AbstractUniqueConstraint uk = cast<AbstractUniqueConstraint>(c);
            if (uk.matchKeys(fk.target.columns)) {
                uk.addSourceConstraint(table_name, fk);
                return;
            }
        }
    }

    private getConstraintsUnlocked() {
        if (constraints) {
            return;
        }
        if (manual) {
            constraints @= new Constraints();
            return;
        }
        getColumnsUnlocked();
        constraints @= getConstraintsImpl();
        # get indexes
        if (!manual && !indexes) {
            indexes @= getIndexesImpl();
        }

        # a key loaded from a database whose keys have indexes of their own that it does not list as indexes has no
        # other index (qore#9636)
        if (!keysHaveUnlistedIndexesImpl()) {
            foreach AbstractConstraint c in (constraints.iterator()) {
                if (!(c instanceof AbstractUniqueConstraint)) {
                    continue;
                }
                AbstractUniqueConstraint uk = cast<AbstractUniqueConstraint>(c);
                uk.findMatchingIndex(indexes);
            }
        }

        inDb = True;
    }

    private getTriggersUnlocked() {
        if (triggers) {
            prepareCatalogName();
            return;
        }
        if (manual) {
            triggers @= new Triggers();
            return;
        }
        prepareCatalogName();
        triggers @= getTriggersImpl();
        inDb = True;
    }

    #! returns @ref True "True" if the current database driver supports the \c "returning" clause in insert statements, @ref False "False" if not
    private bool hasReturningImpl() {
        return True;
    }

    private softlist<auto> getDropSqlImpl(*hash<auto> opt) {
        if (opt.force || opt.cascade || opt.cascade_constraints) {
            throw "OPTION-ERROR", sprintf("%s: cascade table drop options are not supported by database driver %y",
                getDesc(), ds.getDriverName());
        }
        return sprintf("drop table %s", getSqlName());
    }

    private string getSetLoggingSqlImpl(bool enabled) {
        throw "TABLE-LOGGING-NOT-SUPPORTED", sprintf("%s: table logging mode cannot be changed with driver %y",
            getDesc(), ds.getDriverName());
    }

    #! Hook called before SQL generation uses getSqlName() when metadata is already cached (qore#10432)
    private prepareCatalogName() {
    }

    private string getTruncateSqlImpl() {
        prepareCatalogName();
        return sprintf("truncate table %s", getSqlName());
    }

    private list<auto> getSetStatsPreferencesSqlImpl(hash<auto> preferences) {
        throw "STATS-PREFERENCES-NOT-SUPPORTED", sprintf("%s: database driver %y does not support table statistics "
            "preferences", getDesc(), ds.getDriverName());
    }

    #! tries to execute a command so that if an error occurs the current transaction status is not lost
    private auto tryExecArgsImpl(string sql, *softlist<auto> args) {
        return ds.vexec(sql, args);
    }

    #! tries to execute a command so that if an error occurs the current transaction status is not lost
    private auto tryExecRawImpl(string sql) {
        return ds.execRaw(sql);
    }

    #! clears any driver-specific table information
    private clearImpl() {
    }

    private preSetupTableImpl(reference desc, *hash<auto> opt) {
    }

    #! returns @ref True "True" if the database supports table partitioning
    private bool supportsPartitionsImpl() {
        return False;
    }

    #! returns @ref True "True" if the database supports deferrable foreign constraints
    private bool supportsDeferrableForeignConstraintsImpl() {
        return False;
    }

    #! returns @ref True "True" if the driver supports the portable partition method at the requested level
    private bool supportsPartitionMethodImpl(string method, bool subpartition) {
        return method == "range" && !subpartition;
    }

    #! returns @ref True "True" if the database supports the generic named-partition select qualifier
    private bool supportsPartitionReadImpl() {
        return False;
    }

    #! returns @ref True "True" if the driver implements targeted canonical-name partition lookup
    private bool supportsTargetedPartitionLookupImpl() {
        return False;
    }

    private bool supportsPartitionCatalogPagingImpl() {
        return False;
    }

    private hash<PartitionCatalogPage> listPartitionCatalogPageImpl(int maximum_partitions, *hash<auto> cursor) {
        throw "PARTITION-NOT-SUPPORTED", "bounded live partition catalog paging is not supported";
    }

    #! Drivers must explicitly implement the locking, identity and visibility guarantee
    private bool supportsEmptyPartitionDropImpl() {
        return False;
    }

    private bool dropEmptyPartitionImpl(hash<PartitionInfo> expected, int lock_timeout_ms,
            int statement_timeout_ms) {
        throw "PARTITION-NOT-SUPPORTED", "the database driver does not support atomic empty-partition drop";
    }

    #! returns @ref True "True" if the database supports detaching partitions
    private bool supportsPartitionDetachImpl() {
        return False;
    }

    #! returns @ref True "True" if the database supports nontransactional concurrent partition detach
    private bool supportsConcurrentPartitionDetachImpl() {
        return False;
    }

    #! returns @ref True "True" if the database supports exchanging a partition with a standalone table
    private bool supportsPartitionExchangeImpl() {
        return False;
    }

    #! returns @ref True "True" if the database supports automatic partitioning
    private bool supportsAutoPartitioningImpl() {
        return False;
    }

    #! returns @ref True "True" if initial partitions are emitted inline in \c CREATE \c TABLE
    private bool createPartitionsInCreateTableImpl() {
        return False;
    }

    #! Allows a driver to add internal options shared by every statement in full table creation SQL
    /** The options are passed by reference so driver state derived while preparing the table statement is also
        available to subsequent index and constraint generators.

        @since SqlUtil 3.0.0
    */
    private prepareCreateSqlOptionsImpl(reference<hash<auto>> opt) {
    }

    #! maps the portable partition-aligned option to any driver-specific index or constraint options
    /** Common table-state and unique-key validation has already completed when this hook is called.  Drivers only
        need to translate the physical representation; drivers whose indexes are inherently partition-local do not
        need to override it.

        @since SqlUtil 3.0.0
    */
    private preparePartitionAlignedOptionsImpl(string err, string object_kind, string object_name, bool unique,
            hash<auto> object_columns, reference<hash<auto>> opt) {
    }

    #! returns @ref True "True" if every PK and unique key must contain all partition columns
    /** Drivers where partitioned-table DDL requires every unique key to include all partition columns override this
        method.  Drivers supporting global or nonaligned unique keys inherit @ref False "False".

        @since SqlUtil 3.0.0
    */
    private bool partitionUniqueKeysRequireAllColumnsImpl() {
        return False;
    }

    #! Returns @ref True "True" if the declared index \a ix is the index of a key that the table keeps
    /** A database that gives a primary key or a unique constraint an index of the key's name that is not an ordinary
        index of the table (PostgreSQL: see @ref indexIsKeyIndexImpl()) has the declared index of a template that also
        declares the key with the index's name and columns (ex: a unique index and the unique constraint that uses it,
        created with <tt>add constraint X unique using index X</tt>) when the table has that key as well: then the
        index is neither created nor renamed, as the key has it (qore#9636).

        The table's key has the template's name already (the keys are renamed before the indexes are created), but for
        a primary key, which is renamed after them; the columns of both keys are the index's columns in their order,
        so the alignment keeps the key and so its index.

        @since SqlUtil 3.20.0
    */
    private:internal bool keyIndexMatchesUnlocked(AbstractTable t, AbstractIndex ix) {
        if (!keysHaveUnlistedIndexesImpl() || !indexIsKeyIndexImpl(ix)) {
            return False;
        }
        list<string> cols = ix.columns.keys();
        if (!t.primaryKey.empty() && t.primaryKey.getName() == ix.name) {
            # the table's primary key is renamed to the template's name in place, if its name is another
            return t.primaryKey.keys() == cols && !primaryKey.empty() && primaryKey.keys() == cols;
        }
        *AbstractConstraint tc = t.constraints && t.constraints.hasKey(ix.name) ? t.constraints{ix.name} : NOTHING;
        *AbstractConstraint c = constraints && constraints.hasKey(ix.name) ? constraints{ix.name} : NOTHING;
        return tc instanceof AbstractUniqueConstraint && c instanceof AbstractUniqueConstraint
            && cast<AbstractUniqueConstraint>(tc).keys() == cols && cast<AbstractUniqueConstraint>(c).keys() == cols;
    }

    #! Returns @ref True "True" if the template's primary key, which the table lacks, is added with the table's index of its name
    /** where keys have indexes of their own that are not ordinary indexes, the template's primary key has the
        declared index of its name as its index, with its columns in their order and the form of a key's index, and
        the table's index of that name is aligned to it, or, when the indexes are not aligned, has the form of a key's
        index with the key's columns in their order

        @since SqlUtil 3.20.0
    */
    private:internal bool primaryKeyTakesTableIndexUnlocked(AbstractTable t, *hash<auto> opt) {
        string name = t.primaryKey.getName();
        if (!keysHaveUnlistedIndexesImpl() || t.primaryKey.getIndex() != name || !t.indexes
            || !t.indexes.hasKey(name)) {
            return False;
        }
        AbstractIndex ix = t.indexes{name};
        if (!indexIsKeyIndexImpl(ix) || ix.columns.keys() != t.primaryKey.keys()) {
            return False;
        }
        # the table's index is aligned to the declared one before the key is added, unless the indexes are omitted
        if (opt.omit.indexes) {
            AbstractIndex live = indexes{name};
            return indexIsKeyIndexImpl(live) && live.columns.keys() == t.primaryKey.keys();
        }
        return True;
    }

    #! Returns @ref True "True" if a primary key or unique constraint of the table has \a name or takes it in the alignment with the template \a t and the options \a opt
    /** as the renames of getAlignSql() do after the indexes are renamed: \c constraint_map (but for the preserved
        check constraints \a preserved_checks), the automatic renames of unique constraints and the rename of a
        primary key with the template's primary key's columns

        @since SqlUtil 3.20.0
    */
    private:internal bool tableKeyTakesNameUnlocked(AbstractTable t, string name, *hash<auto> opt,
            *hash<string, bool> preserved_checks) {
        # the table's primary key with the template's primary key's columns is renamed to its name
        if (!t.primaryKey.empty() && t.primaryKey.getName() == name && !primaryKey.empty()
            && primaryKey.keys() == t.primaryKey.keys()) {
            return True;
        }
        if (!primaryKey.empty() && (primaryKey.getName() == name || opt.constraint_map{primaryKey.getName()} == name)) {
            return True;
        }
        if (!constraints) {
            return False;
        }
        # the names of the table's unique constraints after the renames
        hash<string, AbstractUniqueConstraint> uks = {};
        foreach AbstractConstraint c in (constraints.iterator()) {
            if (c instanceof AbstractUniqueConstraint) {
                uks{c.getName()} = cast<AbstractUniqueConstraint>(c);
            }
        }
        if (uks{name}) {
            return True;
        }
        HashIterator i(opt.constraint_map);
        while (i.next()) {
            string key = i.getKey();
            if (uks{key} && !(foreignConstraints && foreignConstraints.hasKey(key)) && !preserved_checks{key}
                && !preserved_checks{i.getValue()}) {
                AbstractUniqueConstraint uk = remove uks{key};
                uks{i.getValue()} = uk;
            }
        }
        if (t.constraints) {
            foreach string key in (keys uks) {
                AbstractUniqueConstraint uk = uks{key};
                *AbstractUniqueConstraint other;
                if (!t.constraints.hasKey(key) && (other = t.constraints.findEqualUniqueConstraint(uk))
                    && !uks.hasKey(other.getName())) {
                    remove uks{key};
                    uks{other.getName()} = uk;
                }
            }
        }
        return exists uks{name};
    }

    #! Returns @ref True "True" if the declared index \a ix has the form of the index that the database gives a primary key or unique constraint of the index's name, which it does not describe as an ordinary index of the table
    /** Called while the table lock is held.  The default implementation returns @ref False "False": the database
        describes the index of a key as an index of the table, or has no index of a key apart from the key.

        @param ix a declared index of the template

        @return @ref True "True" if a key of the name of \a ix on its columns has \a ix as its index

        @since SqlUtil 3.20.0
    */
    private bool indexIsKeyIndexImpl(AbstractIndex ix) {
        return False;
    }

    #! Returns @ref True "True" if the database gives each primary key and unique constraint an index of its own that it does not describe as an ordinary index of the table
    /** Then a key read from the database is not matched with another index of the table that has its columns.  The
        default implementation returns @ref False "False".

        @since SqlUtil 3.20.0
    */
    private bool keysHaveUnlistedIndexesImpl() {
        return False;
    }

    #! Compares indexes during alignment while the table lock is held
    /** Drivers may normalize expressions against the live table only when expressions_available is True:
        adding or removing columns can make a declared expression unavailable before DDL alignment.
    */
    private bool indexesEqualImpl(AbstractIndex declared, AbstractIndex live, bool expressions_available) {
        return declared.equal(live);
    }

    #! returns recreatable driver-specific index options for a table description
    /** @since SqlUtil 3.0.0
    */
    private *hash<auto> getIndexDescriptionOptionsImpl(AbstractIndex index) {
    }

    #! returns recreatable driver-specific primary-key options for a table description
    /** @since SqlUtil 3.0.0
    */
    private *hash<auto> getPrimaryKeyDescriptionOptionsImpl(AbstractPrimaryKey primary_key) {
    }

    #! returns recreatable driver-specific unique-constraint options for a table description
    /** @since SqlUtil 3.0.0
    */
    private *hash<auto> getUniqueConstraintDescriptionOptionsImpl(AbstractUniqueConstraint constraint) {
    }

    #! returns the table partitioning strategy or @ref nothing if the table is not partitioned
    private *hash<PartitionStrategy> getPartitionStrategyImpl() {
    }

    #! returns the table reference restricted to one validated physical partition
    private string getPartitionReadSqlNameImpl(string partition_name) {
        throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support named partition "
            "qualification in selects", getDesc(), ds.getDriverName());
    }

    #! returns partition descriptions keyed by canonical partition name
    private hash<string, PartitionInfo> getPartitionsImpl() {
        hash<string, PartitionInfo> rv();
        return rv;
    }

    #! returns one partition by canonical name without loading the full partition catalog
    private *hash<PartitionInfo> getPartitionByNameImpl(string partition_name) {
        return;
    }

    #! finds a partition matching the given specification
    private hash<PartitionLookupResult> findPartitionBySpecImpl(hash<PartitionSpec> spec) {
        if (!manual && !partitionsLoaded && supportsTargetedPartitionLookupImpl() && spec.name) {
            *hash<PartitionInfo> info = getPartitionByNameUnlocked(spec.name);
            if (info) {
                if (spec.is_default && info.is_default) {
                    hash<PartitionLookupResult> rv({
                        "status": PartitionLookupStatus::Found,
                        "partition": info,
                    });
                    return rv;
                }
                if (partitionSpecsMatch(spec, info)) {
                    hash<PartitionLookupResult> rv({
                        "status": PartitionLookupStatus::Found,
                        "partition": info,
                    });
                    return rv;
                }
                if (!partitionSpecsHaveComparableDefinition(spec)) {
                    hash<PartitionLookupResult> rv({
                        "status": PartitionLookupStatus::Uncomparable,
                        "reason": "partition specification does not have a typed comparable definition",
                    });
                    return rv;
                }
            } else if (!partitionSpecsHaveComparableDefinition(spec) && !spec.is_default) {
                hash<PartitionLookupResult> rv({
                    "status": PartitionLookupStatus::Uncomparable,
                    "reason": "partition specification does not have a typed comparable definition",
                });
                return rv;
            }
        }

        if (spec.is_default) {
            foreach hash<PartitionInfo> pi in (getPartitionsUnlocked().iterator()) {
                if (pi.is_default) {
                    hash<PartitionLookupResult> rv({
                        "status": PartitionLookupStatus::Found,
                        "partition": pi,
                    });
                    return rv;
                }
            }
            hash<PartitionLookupResult> rv({
                "status": PartitionLookupStatus::NotFound,
            });
            return rv;
        }

        if (!partitionSpecsHaveComparableDefinition(spec)) {
            hash<PartitionLookupResult> rv({
                "status": PartitionLookupStatus::Uncomparable,
                "reason": "partition specification does not have a typed comparable definition",
            });
            return rv;
        }

        bool uncomparable;
        foreach hash<PartitionInfo> pi in (getPartitionsUnlocked().iterator()) {
            if (pi.is_default) {
                continue;
            }
            if (!partitionSpecsHaveComparableDefinition(pi)) {
                uncomparable = True;
                continue;
            }
            if (partitionSpecsMatch(pi, spec)) {
                hash<PartitionLookupResult> rv({
                    "status": PartitionLookupStatus::Found,
                    "partition": pi,
                });
                return rv;
            }
        }

        hash<PartitionLookupResult> rv({
            "status": uncomparable ? PartitionLookupStatus::Uncomparable : PartitionLookupStatus::NotFound,
            "reason": uncomparable ? "one or more existing partitions have SQL-only definitions" : NOTHING,
        });
        return rv;
    }

    #! returns @ref True "True" if automatic partitioning covers the given spec
    private bool partitionAutoStrategyCoversSpecImpl(hash<PartitionSpec> spec) {
        return False;
    }

    #! returns SQL to add a partition
    private string getAddPartitionSqlImpl(hash<PartitionSpec> spec, *hash<auto> opt) {
        throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support adding partitions", getDesc(),
            ds.getDriverName());
    }

    #! returns SQL to drop a partition
    private string getDropPartitionSqlImpl(string partition_name, *hash<auto> opt) {
        throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support dropping partitions", getDesc(),
            ds.getDriverName());
    }

    #! returns SQL to truncate a partition
    private string getTruncatePartitionSqlImpl(string partition_name, *hash<auto> opt) {
        throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support truncating partitions", getDesc(),
            ds.getDriverName());
    }

    #! returns SQL to detach a partition
    private string getDetachPartitionSqlImpl(string partition_name, *hash<auto> opt) {
        throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support detaching partitions", getDesc(),
            ds.getDriverName());
    }

    #! returns SQL to detach a partition concurrently outside a transaction
    private string getDetachPartitionConcurrentlySqlImpl(string partition_name, *hash<auto> opt) {
        throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support concurrent partition "
            "detach", getDesc(), ds.getDriverName());
    }

    #! returns SQL to finalize an interrupted concurrent partition detach
    private string getFinalizePartitionDetachSqlImpl(string partition_name, *hash<auto> opt) {
        throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support finalizing concurrent "
            "partition detach", getDesc(), ds.getDriverName());
    }

    #! returns SQL to exchange a partition with a standalone table
    private string getExchangePartitionSqlImpl(string partition_name, AbstractTable exchange_table,
            *hash<auto> opt) {
        throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support exchanging partitions",
            getDesc(), ds.getDriverName());
    }

    #! returns the name of the standalone table that a detached partition becomes
    /** detach-capable drivers override this to derive the standalone relation's name from the partition name;
        used by detachPartition() to construct the returned @ref AbstractTable

        @since SqlUtil 3.0.0
    */
    private string getDetachedTableNameImpl(string partition_name) {
        throw "PARTITION-NOT-SUPPORTED", sprintf("%s: database driver %y does not support detaching partitions", getDesc(),
            ds.getDriverName());
    }

    #! returns @ref True "True" if the exception indicates that the partition already exists
    /** used by ensurePartition() to treat a concurrent duplicate-create race as success; partition-capable
        drivers override this to recognize the driver-specific "relation/partition already exists" error

        @since SqlUtil 3.0.0
    */
    private bool isPartitionExistsErrorImpl(hash<ExceptionInfo> ex) {
        return False;
    }

    #! returns @ref True "True" if partition DDL participates in the caller's transaction (and therefore a failed
    #! statement aborts it)
    /** drivers where partition DDL is transactional (e.g. PostgreSQL) return @ref True so that ensurePartition()
        wraps the CREATE in a savepoint and can recover from a concurrent-create error by rolling back to it and
        re-resolving; drivers that auto-commit DDL (Oracle, MySQL) inherit the default @ref False, where a failed
        statement leaves the transaction usable and no savepoint is needed

        @since SqlUtil 3.0.0
    */
    private bool partitionDdlIsTransactionalImpl() {
        return False;
    }

    #! performs driver-specific partition creation validation
    /** The default implementation accepts the structurally and generically validated specification.

        @since SqlUtil 3.0.0
    */
    private validatePartitionCreationImpl(hash<PartitionSpec> spec, string err) {
    }

    #! returns driver-specific add-partition option declarations
    /** @since SqlUtil 3.0.0
    */
    private hash<auto> getAddPartitionOptionsImpl() {
        return {};
    }

    #! returns driver-specific drop-partition option declarations
    /** @since SqlUtil 3.0.0
    */
    private hash<auto> getDropPartitionOptionsImpl() {
        return {};
    }

    #! returns driver-specific truncate-partition option declarations
    /** @since SqlUtil 3.0.0
    */
    private hash<auto> getTruncatePartitionOptionsImpl() {
        return {};
    }

    #! returns driver-specific detach-partition option declarations
    /** @since SqlUtil 3.0.0
    */
    private hash<auto> getDetachPartitionOptionsImpl() {
        return {};
    }

    #! returns driver-specific exchange-partition option declarations
    /** @since SqlUtil 3.0.0
    */
    private hash<auto> getExchangePartitionOptionsImpl() {
        return {};
    }

    #! normalizes the automatic-partition policy for semantic alignment comparison
    /** The default implementation preserves all declared keys.  Drivers can normalize equivalent policy
        representations.

        @since SqlUtil 3.0.0
    */
    private *hash<auto> normalizePartitionAutoPolicyForAlignmentImpl(*hash<auto> policy) {
        if (!policy) {
            return;
        }
        return {} + policy;
    }

    #! returns structurally meaningful driver partition configuration for semantic alignment comparison
    /** The default implementation preserves the declared driver configuration.  Drivers should select only
        configuration that affects the physical table structure and omit derived catalog metadata.

        @since SqlUtil 3.0.0
    */
    private *hash<auto> normalizePartitionStrategyDriverForAlignmentImpl(hash<PartitionStrategy> strategy) {
        return strategy.driver;
    }

    #! returns recreatable driver-specific partition options for a table description
    /** The default implementation returns no options.  Driver implementations must explicitly select
        configuration from PartitionInfo::driver and must not return runtime catalog metadata.

        @since SqlUtil 3.0.0
    */
    private *hash<auto> getPartitionDescriptionDriverOptionsImpl(hash<PartitionInfo> info) {
        return;
    }

    #! refuses the changes of a table alignment that the database cannot make with any version
    /** Called by @ref SqlUtil::AbstractTable::getAlignSql() "AbstractTable::getAlignSql()" after the table, its
        columns, indexes and constraints are renamed and the indexes and constraints that are not in the template are
        dropped, before the columns are aligned and the indexes and constraints of the template are added.

        A driver whose database cannot make some changes to an existing table with any version, but can make a
        column change only from a version on, raises the exception for the former here, so that an alignment reports
        the same refusal with every version of the database; otherwise the column change, which is aligned first,
        would be refused first by an older version.  The default implementation does nothing.

        @param t the template table that the current table is aligned to
        @param opt the alignment options; see @ref SqlUtil::AbstractTable::AlignTableOptions

        @note the locks of both tables are held when this method is called

        @since SqlUtil 3.11.0
    */
    private checkAlignChangesImpl(AbstractTable t, *hash<auto> opt) {
    }

    #! Returns the table name to write in the into clause of the select of a create-as-select, if any
    /** A database whose create-as-select is a select into (SQL Server) returns the name of the table, which
        is then written after the select list of the select given to getCreateAsSelectSqlImpl(); the default
        implementation returns @ref nothing

        @param opt the create-as-select options

        @return the table name to write in the into clause of the select, or @ref nothing for no into clause

        @since %SqlUtil 3.11.0
    */
    private *string getCreateAsSelectIntoNameImpl(*hash<auto> opt) {
    }

    #! Reimplement in subclasses to provide driver-specific create-as-select SQL
    private string getCreateAsSelectSqlImpl(string select_sql, *hash<auto> opt) {
        if (opt.replace) {
            throw "OPTION-ERROR", sprintf("%s: create-as-select option %y is not supported by database driver %y",
                getDesc(), "replace", ds.getDriverName());
        }
        return sprintf("create table %s as %s", getSqlName(), select_sql);
    }

    #! returns the type for number / numeric columns for the database so that data conversions can be handled properly
    /** @since SqlUtil 1.6
    */
    private abstract AbstractDataProviderType getNumericTypeImpl(string type_name, bool nullable, *hash<auto> options);

    private abstract *hash<auto> doReturningImpl(hash<auto> opt, reference<string> sql, list<auto> args);

    #! executes the SQL of an insert that doReturningImpl() made for another row, with the values of a row
    /** A bulk insert on a driver without array binds inserts each row with the SQL that doReturningImpl() made for
        the first row; a driver whose SQL gives the values in another form than one result (ex: SQL Server's batch of
        statements) overrides it

        @param opt the insert options
        @param sql the SQL that doReturningImpl() made
        @param args the values of the row

        @return the values of the row's columns that the \c "returning" option names, each in a list of one value, as
        @ref Qore::SQL::AbstractDatasource::exec() "exec()" gives a select's result

        @since SqlUtil 3.11.0
    */
    private *hash<auto> execReturningImpl(hash<auto> opt, string sql, list<auto> args) {
        return execData(opt, sql, args);
    }

    #! Returns trailing output placeholder bind arguments for a \c "returning" option
    /** Drivers whose \c "returning" clause binds explicit output placeholders (such as Oracle \c RETURNING ... INTO)
        override this method to return the placeholder type arguments in clause order so subsequent bulk blocks bind
        the same output types as the first block.  Drivers that return a result set instead of output placeholders
        return an empty list.

        @param opt the insert options hash (containing \c "returning")
        @return a list of output placeholder bind arguments, or an empty list

        @since SqlUtil 3.43
    */
    list<auto> getReturningBindArgs(*hash<auto> opt) {
        return ();
    }

    #! Normalizes a \c "returning" output hash from a prepared statement to column names
    /** Drivers that rename non-identifier output placeholder names override this method to map them back to the
        original column names.

        @param rv the raw output hash from the statement
        @param opt the insert options hash (containing \c "returning")
        @return the normalized output hash

        @since SqlUtil 3.43
    */
    *hash<auto> normalizeReturningOutput(*hash<auto> rv, *hash<auto> opt) {
        return rv;
    }

    #! Returns @ref True "True" if inserting the given row requires row-by-row execution
    /** Drivers that execute bulk inserts containing certain column value shapes (such as PostgreSQL array columns)
        one row at a time rather than with array binds override this method so callers reusing a prepared statement
        across blocks can delegate each block to insert().  The default implementation returns @ref False "False".

        @param row the row or hash-of-lists block to inspect
        @param bulk @ref True "True" when the caller already knows \a row is a hash-of-lists block (internal, used by
        @ref BulkSqlUtil::BulkInsertOperation "BulkInsertOperation")
        @return @ref True "True" if inserting \a row requires row-by-row execution, @ref False "False" otherwise

        @since SqlUtil 3.43
    */
    bool isRowByRowInsert(hash<auto> row, bool bulk = False) {
        delete bulk;
        return False;
    }

    private abstract bool emptyImpl();

    #! returns a string for use in SQL queries representing the DB-specific value of the argument; returns NOTHING if the type cannot be converted to an SQL string
    private abstract *string getSqlValueImpl(auto v);

    #! returns @ref True "True" if the table exists in the DB, @ref False "False" if not
    /** this method will only be called if inDb is @ref False "False" and
        should set inDb = True if it returns @ref True "True"
        */
    private abstract bool checkExistenceImpl();

    #! returns @ref True "True" if the database support tablespaces
    private abstract bool supportsTablespacesImpl();

    #! returns @ref True "True" if the database links constraints to indexes (ie dropping the constraint drops the index, etc)
    private abstract bool constraintsLinkedToIndexesImpl();

    #! returns @ref True "True" if the database automatically creates a unique constraint when a unique index is created (ex: mysql)
    private abstract bool uniqueIndexCreatesConstraintImpl();

    private abstract setupTableImpl(hash<auto> desc, *hash<auto> opt);

    private abstract Columns describeImpl();
    private abstract AbstractPrimaryKey getPrimaryKeyImpl();
    #! Always called with the lock held
    private abstract Indexes getIndexesImpl();
    private abstract ForeignConstraints getForeignConstraintsImpl(*hash<auto> opt);

    #! Driver implementation of describeForeignConstraints(); always called with the lock held
    /** Not abstract so external @ref AbstractTable subclasses continue to compile unchanged.  The default
        implementation derives plain descriptions from @ref getForeignConstraintsUnlocked() with owner, referenced key,
        enforcement, and validation fields set to @ref nothing.
    */
    private hash<string, hash<ForeignConstraintInfo>> describeForeignConstraintsImpl() {
        getForeignConstraintsUnlocked();
        hash<string, hash<ForeignConstraintInfo>> rv();
        foreach AbstractForeignConstraint fk in (foreignConstraints.iterator()) {
            list<string> scols = fk.keys();
            list<string> tcols = fk.target.columns.keys();
            list<hash<ForeignConstraintColumnPairInfo>> pairs = ();
            for (int i = 0; i < scols.size(); ++i) {
                pairs += <ForeignConstraintColumnPairInfo>{
                    "source_column": scols[i],
                    "target_column": i < tcols.size() ? tcols[i] : NOTHING,
                };
            }
            string fk_name = fk.getName();
            rv{fk_name} = <ForeignConstraintInfo>{
                "name": fk_name,
                "source_table": name,
                "target_table": fk.target.table,
                "columns": pairs,
                "deferrable": fk.deferrable,
                "initially_deferred": fk.initially_deferred,
                "on_delete": fk.on_delete,
                "on_update": fk.on_update,
            };
        }
        return rv;
    }

    private abstract Constraints getConstraintsImpl();
    private abstract Triggers getTriggersImpl();
    #! returns @ref True if a trigger inherited/cloned from a partitioned parent satisfies the template trigger \a trig
    private bool hasClonedTriggerImpl(AbstractTrigger trig) {
        return False;
    }

    #! compares a template trigger \a template_trig against an existing database trigger \a db_trig
    private bool triggersEqualImpl(AbstractTrigger template_trig, AbstractTrigger db_trig) {
        return template_trig.equal(db_trig);
    }

    #! returns the leading clause of a \c CREATE TABLE statement (i.e. \c "create table <name>")
    /** Temporary-table-capable drivers reimplement this method to inject the driver-specific temporary-table
        keyword (e.g. \c "create temp table", \c "create temporary table", \c "create private temporary table")
        when @ref isTempTable() returns @ref True "True".  Drivers must call this method from
        @ref getCreateTableSqlImpl() instead of hardcoding the \c "create table" prefix.

        @since %SqlUtil 3.1
    */
    private string getCreateTableStartSql() {
        return sprintf("create table %s", getSqlTableName());
    }

    #! returns the name of the table without any schema for SQL, as getSqlIdentifier() returns it
    /** @since SqlUtil 3.11.0
    */
    private string getSqlTableName() {
        return getSqlIdentifier(name);
    }

    #! returns any trailing clause to append to a temporary-table \c CREATE statement (e.g. \c " on commit drop")
    /** returns an empty string for normal tables and for drivers that do not use a trailing temporary-table clause;
        temporary-table-capable drivers (e.g. pgsql, oracle private temporary tables) reimplement this to append
        the appropriate \c "on commit" clause based on @ref getTempScope()

        @since %SqlUtil 3.1
    */
    private string getCreateTableTempClauseSql() {
        return "";
    }

    private abstract string getCreateTableSqlImpl(*hash<auto> opt);
    private abstract *list<auto> getCreateMiscSqlImpl(*hash<auto> opt, bool cache);
    private abstract string getCreateSqlImpl(list<auto> l);
    private abstract string getRenameSqlImpl(string new_name);
    private abstract *list<auto> getAlignSqlImpl(AbstractTable t, *hash<auto> opt);

    private abstract AbstractColumn addColumnImpl(string cname, hash<auto> opt, bool nullable = True);
    private abstract AbstractPrimaryKey addPrimaryKeyImpl(string cname, hash<auto> ch, *hash<auto> opt);
    private abstract AbstractIndex addIndexImpl(string iname, bool enabled, hash<auto> ch, *hash<auto> opt);
    private abstract AbstractForeignConstraint addForeignConstraintImpl(string cname, hash<auto> ch, string table, hash<auto> tch, *hash<auto> opt);
    private abstract AbstractCheckConstraint addCheckConstraintImpl(string cname, string src, *hash<auto> opt);
    private abstract AbstractUniqueConstraint addUniqueConstraintImpl(string cname, hash<auto> ch, *hash<auto> opt);

    private abstract AbstractTrigger addTriggerImpl(string tname, string src, *hash<auto> opt);

    #! tries to insert a row, if there is a duplicate key, then it returns @ref False "False", if successful, returns @ref True "True"
    private abstract bool tryInsertImpl(string sql, hash<auto> row);

    #! returns the qore type -> column type map
    private abstract hash<auto> getQoreTypeMapImpl();

    #! returns the type name -> type description hash
    private abstract hash<auto> getTypeMapImpl();

    #! processes a string for use in SQL select statements when there is an "order by" and "offset" argument
    private abstract doSelectOrderByWithOffsetSqlInternImpl(reference<hash<QueryInfo>> info, reference<string> sql,
        list<auto> coll);

    #! processes a string for use in SQL select statements when there is a "limit" argument, but no "orderby" or "offset" arguments
    private abstract doSelectLimitOnlyInternImpl(reference<hash<QueryInfo>> info, reference<string> sql);

    #! db-specific copy actions
    private abstract copyImpl(AbstractTable old);

    #! get DB-specific savepoint helper
    /** @param savepoint the savepoint string, if not given a unique savepoint string will be generated

        @since SqlUtil 1.6
    */
    private abstract AbstractSavepointHelper getSavepointHelperImpl(*string savepoint);

    #! Returns True if the exception was raised because of a duplicate row / key error
    /** @since SqlUtil 1.7.3
    */
    private abstract bool isDuplicateRowErrorImpl(hash<ExceptionInfo> ex);
}
}
