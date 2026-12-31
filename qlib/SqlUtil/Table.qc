# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Table class definition

/* Table.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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
#! represents a database table; this class embeds an AbstractTable object that is created automatically in the constructor based on the database driver for the AbstractDatasource object providing the database connection
/** Driver-specific modules that provide the AbstractTable implementation embedded in this class are loaded on demand based on the driver's name.
    The driver-specific module's name is generated based on the db-driver's name with the first letter capitalized then with \c "SqlUtil" appended.

    @note SqlUtil::Table does not provide any functionality except it is able to create
            real low level AbstractTable inherited object. All functionality is provided
            by embedded AbstractTable object.

    For example:
    - \c "oracle": @ref oraclesqlutilintro "OracleSqlUtil"
    - \c "pgsql": @ref pgsqlsqlutilintro "PgsqlSqlUtil"
    - \c "mysql": @ref mysqlsqlutilintro "MysqlSqlUtil"

    etc.

    @note Objects of Table class can hold AbstractTable pointing to a view in Oracle.
*/
public class Table {
    private:internal {
        # the embedded AbstractTable object that actually provides the functionality for this class; private:internal,
        # as a subclass that replaced it would act on another object's connection with the checks of this one
        # (qore#8977)
        AbstractTable t;
    }

    #! creates the Table object
    /** @par Example:
        @code{.py}
Table table(ds, "table");
        @endcode

        @param ds the AbstractDatasource object used to provide the DB connection
        @param name the name of the table
        @param opts a hash of options for the table creation string; see @ref SqlUtil::AbstractTable::TableOptions for common options; each driver can support additional driver-specific options

        @throw TABLE-DRIVER-ERROR no database-specific module can be loaded
        @throw OPTION-ERROR invalid or unsupported option passed
    */
    constructor(AbstractDatasource ds, string name, *hash<auto> opts) {
        t = AbstractTable::getTable(ds, name, opts);
    }

    #! creates the Table object
    /** @par Example:
        @code{.py}
Table table("pgsql:user/pass@db%host", "table");
        @endcode

        @param ds a datasource description string in the format that can be parsed by parse_datasource()
        @param name the name of the table
        @param opts a hash of options for the table creation string; see @ref SqlUtil::AbstractTable::TableOptions for common options; each driver can support additional driver-specific options

        @throw TABLE-DRIVER-ERROR no database-specific module can be loaded
        @throw OPTION-ERROR invalid or unsupported option passed
        @note this variant is in the \c DATABASE @ref functional_domain_constants "functional domain": code that is
        restricted with @ref Qore::PO_NO_DATABASE "PO_NO_DATABASE" cannot call it (since SqlUtil 3.11.0)
        @throw PERMISSION-DENIED the calling code is restricted from the \c DATABASE domain (since SqlUtil 3.11.0)
    */
    constructor(string ds, string name, *hash<auto> opts) [dom=DATABASE] {
        t = AbstractTable::getTable(ds, name, opts);
    }

    #! creates the Table object
    /** @par Example:
        @code{.py}
Table table("pgsql:user/pass@db%host", "table");
        @endcode

        @param ds a hash giving parameters for the new datasource with the following possible keys (the \c "type" key is mandatory, also usable with the output of the parse_datasource() function):
        - \c type: (@ref string_or_nothing_type "*string") The name of the database driver to use; this key is mandatory; if not present, an exception will be raised. See @ref sql_constants for builtin constants for DBI drivers shipped with Qore, or see the DBI driver documentation to use an add-on driver (this string should be the name of the driver to be loaded)
        - \c user: (@ref string_or_nothing_type "*string") The user name for the new connection
        - \c pass: (@ref string_or_nothing_type "*string") The password for the new connection
        - \c db: (@ref string_or_nothing_type "*string") The database name for the new connection
        - \c charset: (@ref string_or_nothing_type "*string") The database-specific name of the character encoding to use for the new connection. Also see Qore::SQL::Datasource::setDBCharset() for a method that allows this parameter to be set after the constructor. If no value is passed for this parameter, then the database character encoding corresponding to the default character encoding for the %Qore process will be used instead.
        - \c host: (@ref string_or_nothing_type "*string") The host name for the new connection
        - \c port: (@ref softint_type "softint") The port number for the new connection
        - \c options: (@ref hash_or_nothing_type "*hash") Any options for the new connection
        @param name the name of the table
        @param opts a hash of options for the table creation string; see @ref SqlUtil::AbstractTable::TableOptions for common options; each driver can support additional driver-specific options

        @throw TABLE-DRIVER-ERROR no database-specific module can be loaded
        @throw OPTION-ERROR invalid or unsupported option passed
        @note this variant is in the \c DATABASE @ref functional_domain_constants "functional domain": code that is
        restricted with @ref Qore::PO_NO_DATABASE "PO_NO_DATABASE" cannot call it (since SqlUtil 3.11.0)
        @throw PERMISSION-DENIED the calling code is restricted from the \c DATABASE domain (since SqlUtil 3.11.0)
    */
    constructor(hash<auto> ds, string name, *hash<auto> opts) [dom=DATABASE] {
        t = AbstractTable::getTable(ds, name, opts);
    }

    #! creates the object from a table description hash
    /** @param ds the AbstractDatasource for the connection to the database
        @param desc a @ref table_desc_hash "table description hash" describing the table
        @param name the name of the table
        @param opts an optional hash of options for the table creation string; see @ref SqlUtil::AbstractTable::TableOptions for common options; each driver can support additional driver-specific options

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw DESCRIPTION-ERROR invalid or unsupported description hash value passed
        @note The calling code gives the datasource, so the table caches of the foreign constraints of the table get
        their target tables also for code without access of its own to the application's data, which reaches every
        table of the connection by its name with the datasource; only for the code of the %Program that creates the
        table, not for other code that it gives the table to (see @ref sqlutil_sandbox_table_names)
    */
    constructor(AbstractDatasource ds, hash<auto> desc, string name, *hash<auto> opts) {
        # the SQL source of the description of code whose sandbox refuses SQL text is refused by
        # AbstractTable::setupTable(), which this constructor calls for the same caller (qore#9135)
        # the table is a template: the driver reads nothing from the catalog for it, but values of the connection,
        # which it shares through the template cache (issue #5584); it is created with the datasource that the
        # calling code gave (qore#8947)
        if (!opts.table_cache) {
            opts.table_cache = new Tables();
        }
        hash<auto> topts = {"template": opts.table_cache, "caller_datasource": True};
        # the internal option of AbstractTable::getTable() with which the library gives the table the owner of the
        # object on whose connection it creates it, before the target tables of its foreign constraints are created
        # (qore#8977); it is not an option of the table
        if (exists opts.datasource_of) {
            topts.datasource_of = remove opts.datasource_of;
        }
        t = AbstractTable::getTable(ds, name, topts);
        t.setupTable(desc, opts);
    }

    #! returns the AbstractTable object contained by this object
    AbstractTable getTable() {
        return t;
    }

    #! returns the datasource of the contained AbstractTable object
    /** The method is declared rather than reached through methodGate(), whose call of the contained object's
        @ref SqlUtil::AbstractSqlUtilBase::getDatasource() "getDatasource()" is a call of the library's own code: it
        gives the connection to the code that AbstractTable::getDatasource() gives it to (qore#8977)

        @throw PERMISSION-DENIED the calling code is restricted from database access, does not own the contained object
        (see @ref SqlUtil::AbstractSqlUtilBase::getCallerConnectionOwner()
        "AbstractSqlUtilBase::getCallerConnectionOwner()") and is not library code

        @since %SqlUtil 3.12.0 the restriction
    */
    Qore::SQL::AbstractDatasource getDatasource() {
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = t.getCallerConnectionOwner();
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        return t.getDatasource();
    }

    public {
        #! The methods of the contained AbstractTable object that methodGate() forwards for any caller
        /** methodGate() forwards these methods for any code that holds the wrapper: they neither give the connection of
            the contained object nor run arbitrary raw SQL that the caller gives on it (see
            @ref sqlutil_sandbox_connection_sql_text).  Under Option C (qore#9562), table-owned statement/iterator
            methods (\c getStatement*(), \c getRowIterator*()) and description getters (\c describe(),
            \c getPrimaryKey(), \c findUniqueConstraint(), \c matchAnyUnique(), \c getIndexes(),
            \c getForeignConstraints(), \c describeForeignConstraints(), \c getConstraints(), \c getTriggers(),
            \c getUniqueConstraintIterator()) are
            forwarded for borrowers of a
            lent Table.  methodGate() forwards any other method (such as
            @ref SqlUtil::AbstractSqlUtilBase::getDatasource() "getDatasource()", the \c tryExec*() methods,
            @ref SqlUtil::AbstractTable::setDatasource() "setDatasource()", and the public methods of a driver's
            subclass) only after the check of getDatasource() (code restricted from database access gets the connection
            only of an object that it created): the check fails closed for a method that is not in this list.  A call
            of a method of this list with an argument hash that sets the
            @ref sql_callback_executed "sql_callback_executed option", which changes the contained object without the
            database, is forwarded only after the same check (see @ref sqlutil_sandbox_object_changes)

            @since %SqlUtil 3.12.0
        */
        const ForwardedMethods = {
            "beginBoundedMaintenanceTransaction": True, "beginBoundedOfflineMaintenanceTransaction": True,
            "beginBoundedTransaction": True, "beginOfflineRewriteTransaction": True, "beginTransaction": True,
            "bindEmptyStringsAsNull": True, "bulkInsert": True, "bulkLoadBegin": True, "bulkLoadEnd": True,
            "bulkLoadRows": True, "cache": True, "callerMayUseConnection": True, "checkAlignmentRecovery": True,
            "checkExistence": True, "clear": True, "commit": True, "create": True, "createAsSelect": True,
            "createAsSelectCommit": True, "createAsSelectWithInfo": True, "createCommit": True, "createNoCommit": True,
            "del": True, "delCommit": True, "delDpql": True, "delDpqlCommit": True, "delDpqlWithInfo": True,
            "delNoCommit": True, "delWithInfo": True, "describe": True, "describeForeignConstraints": True,
            "detachPartition": True, "detachPartitionCommit": True,
            "detachPartitionConcurrently": True, "drop": True, "dropCommit": True, "dropEmptyPartition": True,
            "dropEmptyPartitionCommit": True, "dropNoCommit": True, "dropPartition": True, "dropPartitionCommit": True,
            "empty": True, "emptyData": True, "exchangePartition": True, "exchangePartitionCommit": True,
            "finalizePartitionDetach": True, "find": True, "findAll": True, "findPartitionBySpec": True,
            "findSingle": True, "findUniqueConstraint": True, "getAddForeignConstraintSql": True, "getAddPrimaryKeySql": True,
            "getAddUniqueConstraintSql": True, "getAliasSqlName": True, "getBaseType": True,
            "getBulkUpdateClosure": True, "getBulkUpsertClosure": True, "getCallerConnectionOwner": True,
            "getColumnByteSizes": True, "getColumnDataField": True, "getColumnDataType": True,
            "getColumnMigrationInfo": True, "getColumnSqlName": True, "getColumnSqlNames": True, "getComment": True,
            "getConstraints": True,
            "getCreateAsSelectSql": True, "getCreateAsSelectSqlWithInfo": True, "getCreateConstraintsSql": True,
            "getCreateForeignConstraintsSql": True, "getCreateIndexesSql": True, "getCreateMiscSql": True,
            "getCreatePrimaryKeySql": True, "getCreateSql": True, "getCreateSqlString": True, "getCreateTableSql": True,
            "getCreateTriggersSql": True, "getDatasourceDesc": True, "getDatasourceOwner": True, "getDbType": True,
            "getDelimitedAliasName": True, "getDesc": True, "getDescriptionHash": True,
            "getDetachPartitionConcurrentlySql": True, "getDetachPartitionSql": True, "getDriverName": True,
            "getDriverOptionKeys": True, "getDropAllConstraintsAndIndexesOnColumnSql": True, "getDropColumnSql": True,
            "getDropConstraintIfExistsSql": True, "getDropConstraintSql": True, "getDropIndexSql": True,
            "getDropPartitionSql": True, "getDropPrimaryKeySql": True, "getDropSql": True, "getDropTriggerSql": True,
            "getExchangePartitionSql": True, "getExpressionArg": True, "getExpressionMap": True,
            "getFinalizePartitionDetachSql": True, "getForeignConstraints": True, "getIndexes": True, "getInsertArgs": True, "getInsertFromSelectSql": True,
            "getInsertFromSelectSqlWithInfo": True, "getMessageName": True, "getName": True, "getNumericType": True,
            "getOrClause": True, "getPartition": True, "getPartitionStrategy": True, "getPrimaryKey": True, "getRecordType": True,
            "getRecursiveQueryRecordType": True, "getRenameColumnSql": True, "getRenameSql": True,
            "getReturningBindArgs": True, "getRowIterator": True, "getRowIteratorNoExec": True,
            "getSavepointHelper": True, "getSelectDpqlSql": True, "getSelectSql": True, "getSetLoggingSql": True,
            "getSetStatsPreferencesSql": True, "getSqlFromList": True, "getSqlIdentifier": True, "getSqlName": True,
            "getSqlValue": True, "getStatement": True, "getStatementNoExec": True, "getStatementNoExecWithInfo": True,
            "getStatementWithInfo": True, "getSubtableFromObject": True, "getSubtableFromString": True, "getTempScope": True,
            "getTriggers": True, "getTruncatePartitionSql": True, "getTruncateSql": True, "getUniqueConstraintIterator": True, "getUpdateSql": True, "getUpsertClosure": True,
            "getUpsertClosureWithValidation": True, "getWhereOperatorMap": True, "hasArrayBind": True,
            "hasColumn": True,
            "hasBulkLoad": True, "hasReturning": True, "inDb": True, "insert": True, "insertCommit": True,
            "insertFromIterator": True, "insertFromIteratorCommit": True, "insertFromIteratorNoCommit": True,
            "insertFromSelect": True, "insertFromSelectCommit": True, "insertFromSelectNoCommit": True,
            "insertFromSelectWithInfo": True, "insertNoCommit": True, "insertWithInfo": True,
            "isDuplicateRowError": True, "isForeignConstraintTarget": True, "isLockNotAvailable": True,
            "isOwnTableName": True,
            "isPreCreatedTempTable": True, "isRowByRowInsert": True, "isTempTable": True, "listPartitionCatalogPage": True,
            "listPartitions": True, "lockNotAvailableReleasesLocks": True, "matchAnyUnique": True,
            "normalizeReturningOutput": True, "parseDpqlFieldExpression": True,
            "parseDpqlSearchExpression": True, "parseDpqlSelectColumns": True, "parseDpqlUpdateSet": True,
            "prepareDpqlSelectHash": True, "rename": True,
            "requireUniqueOrderByWithOffsetLimit": True, "rollback": True, "rowCount": True, "select": True,
            "selectDpql": True, "selectDpqlWithInfo": True, "selectRow": True, "selectRowDpql": True,
            "selectRowDpqlWithInfo": True, "selectRowWithInfo": True, "selectRows": True, "selectRowsDpql": True,
            "selectRowsDpqlWithInfo": True, "selectRowsWithInfo": True, "selectWithInfo": True, "setInDb": True,
            "setLogging": True, "setLoggingCommit": True, "setStatsPreferences": True,
            "setStatsPreferencesCommit": True, "setTempScope": True, "supportsAutoPartitioning": True,
            "supportsBoundedMaintenanceTransactions": True, "supportsBoundedTransactions": True,
            "supportsColumnByteSizes": True, "supportsConcurrentPartitionDetach": True,
            "supportsDeferrableForeignConstraints": True, "supportsEmptyPartitionDrop": True, "supportsLockWait": True,
            "supportsNonKeyUpdateLocks": True, "supportsPartitionCatalogPaging": True, "supportsPartitionDetach": True,
            "supportsPartitionExchange": True, "supportsPartitionMethod": True, "supportsPartitionRead": True,
            "supportsPartitions": True, "supportsRecursiveQueries": True, "supportsTableComments": True,
            "supportsTableLogging": True, "supportsTargetedPartitionLookup": True, "testMatchAnyUnique": True,
            "transformBulkBindArgs": True, "truncate": True, "truncateCommit": True, "truncateNoCommit": True,
            "truncatePartition": True, "truncatePartitionCommit": True, "update": True, "updateCommit": True,
            "updateDpql": True, "updateDpqlCommit": True, "updateDpqlWithInfo": True, "updateNoCommit": True,
            "updatePhysicalPlacement": True, "updateWithInfo": True, "upsert": True, "upsertCommit": True,
            "upsertFromIterator": True, "upsertFromIteratorCommit": True, "upsertFromIteratorNoCommit": True,
            "upsertFromSelect": True, "upsertFromSelectCommit": True, "upsertFromSelectNoCommit": True,
            "upsertNoCommit": True, "usesDatasource": True, "validateTableShape": True,
        };
    }

    #! executes a method on the contained AbstractTable object
    /** See @ref SqlUtil::AbstractTable API for reference

        An argument that is a Table object is given to the method as the AbstractTable object that it contains, so
        a Table can be given wherever an AbstractTable argument is expected (ex: the source table of
        @ref SqlUtil::AbstractTable::insertFromSelect() "AbstractTable::insertFromSelect()")
        */
    auto methodGate(string meth) {
        # methodGate() is library code that calls the method that the caller names: the methods of the contained object
        # that give the connection, or run SQL that the caller gives on it, check the frame of their caller, which is
        # this method then, so methodGate() makes the check itself for every method that is not in the allow-list
        # ForwardedMethods (qore#8977): it fails closed for a method that the list does not name; the check is in this
        # method itself, as it reads the frame of the method that calls it
        # a method of the list is forwarded without the check unless an option of the call changes the contained object
        # without the database (the "sql_callback_executed" option of the get*Sql() methods, qore#8947), which the
        # object shares with the other code that holds it: the wrapper does not forward that option for code restricted
        # from database access that did not create the object (the methods also check it, for the code that the library
        # acts for); a typed hash argument that does not declare the key does not set it
        if (!ForwardedMethods{meth} || (select argv, $1.typeCode() == NT_HASH && $1.hasKey("sql_callback_executed")
                && $1.sql_callback_executed)) {
            *int owner = t.getCallerConnectionOwner();
            if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
                sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                    SandboxManager::getCallerProgramId());
            }
            # a method of a driver that takes SQL text, for code whose sandbox refuses SQL text: the driver's method
            # sees this method, which is the code of another library module, as its caller, so the check is made here;
            # a method that SqlUtil defines refuses the caller of this method itself, as calls within a module are not
            # frames (qore#9135)
            if (!SandboxManager::isCallerRawSqlAllowed()) {
                *string what = sqlutil_method_sql_text(meth, argv);
                if (what) {
                    sqlutil_check_caller_sql_text(owner, NOTHING, SandboxManager::getImmediateCaller(), what);
                }
            }
        }
        # issue #6321: the methods of AbstractTable take an AbstractTable, which a Table is not
        for (int i = 0; i < argv.size(); ++i) {
            if (argv[i] instanceof Table) {
                argv[i] = cast<Table>(argv[i]).getTable();
            }
        }
        return call_object_method_args(t, meth, argv);
    }

} # class Table
}
