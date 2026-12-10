# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Database class definition

/** Database.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! represents a database; this class embeds an AbstractDatabase object that is created automatically in the constructor based on the database driver for the AbstractDatasource object providing the database connection
/** Driver-specific modules that provide the AbstractDatabase implementation embedded in this class are loaded on demand based on the driver's name.
    The driver-specific module's name is generated based on the db-driver's name with the first letter capitalized then with \c "SqlUtil" appended.

    For example:
    - \c "oracle": @ref oraclesqlutilintro "OracleSqlUtil"
    - \c "pgsql": @ref pgsqlsqlutilintro "PgsqlSqlUtil"
    - \c "mysql": @ref mysqlsqlutilintro "MysqlSqlUtil"

    etc.
*/
public class Database {
    private:internal {
        # the embedded AbstractDatabase object that actually provides the functionality for this class;
        # private:internal, as a subclass that replaced it would act on another object's connection with the checks of
        # this one (qore#8977)
        AbstractDatabase db;
    }

    #! creates the Database object
    /** @par Example:
        @code{.py}
Database db(ds);
        @endcode

        @param ds the AbstractDatasource object used to provide the DB connection
        @param opts a hash of options for the function creation string; see @ref AbstractDatabase::DatabaseOptions for common options; each driver can support additional driver-specific options

        @throw DATABASE-DRIVER-ERROR no database-specific module can be loaded
        @throw OPTION-ERROR invalid or unsupported option passed
    */
    constructor(AbstractDatasource ds, *hash<auto> opts) {
        db = AbstractDatabase::getDatabase(ds, opts);
    }

    #! creates the AbstractDatabase object
    /** @par Example:
        @code{.py}
AbstractDatabase db("pgsql:user/pass@db%host");
        @endcode

        @param ds a datasource description string in the format that can be parsed by parse_datasource()
        @param opts a hash of options for the function creation string; see @ref AbstractDatabase::DatabaseOptions for common options; each driver can support additional driver-specific options

        @throw OPTION-ERROR invalid or unsupported option passed
        @note this variant is in the \c DATABASE @ref functional_domain_constants "functional domain": code that is
        restricted with @ref Qore::PO_NO_DATABASE "PO_NO_DATABASE" cannot call it (since SqlUtil 3.11.0)
        @throw PERMISSION-DENIED the calling code is restricted from the \c DATABASE domain (since SqlUtil 3.11.0)
    */
    constructor(string ds, *hash<auto> opts) [dom=DATABASE] {
        db = AbstractDatabase::getDatabase(ds, opts);
    }

    #! creates the AbstractDatabase object
    /** @par Example:
        @code{.py}
AbstractDatabase db("pgsql:user/pass@db%host");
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
        @param opts a hash of options for the table creation string; see @ref AbstractDatabase::DatabaseOptions for common options; each driver can support additional driver-specific options

        @throw OPTION-ERROR invalid or unsupported option passed
        @note this variant is in the \c DATABASE @ref functional_domain_constants "functional domain": code that is
        restricted with @ref Qore::PO_NO_DATABASE "PO_NO_DATABASE" cannot call it (since SqlUtil 3.11.0)
        @throw PERMISSION-DENIED the calling code is restricted from the \c DATABASE domain (since SqlUtil 3.11.0)
    */
    constructor(hash ds, *hash<auto> opts) [dom=DATABASE] {
        db = AbstractDatabase::getDatabase(ds, opts);
    }

    #! gets the underlying AbstractDatabase
    SqlUtil::AbstractDatabase getDatabase() {
        return db;
    }

    #! returns the datasource of the contained AbstractDatabase object
    /** The method is declared rather than reached through methodGate(), whose call of the contained object's
        @ref SqlUtil::AbstractSqlUtilBase::getDatasource() "getDatasource()" is a call of the library's own code: it
        gives the connection to the code that AbstractDatabase::getDatasource() gives it to (qore#8977)

        @throw PERMISSION-DENIED the calling code is restricted or a tenant, or restricted from database access, owns
        neither the contained object nor its datasource (see
        @ref SqlUtil::AbstractSqlUtilBase::getCallerConnectionOwner() "AbstractSqlUtilBase::getCallerConnectionOwner()")
        and is not library code

        @since %SqlUtil 3.11.0 the restriction
    */
    Qore::SQL::AbstractDatasource getDatasource() {
        # the check is in this method itself, as it reads the frame of the method that calls it
        *int owner = db.getCallerConnectionOwner();
        SandboxManager::checkSecretAccess(owner, "datasource");
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        # code whose sandbox refuses SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql_text(owner, NOTHING, SandboxManager::getImmediateCaller(),
                "SQL text on the connection of the object");
        }
        return db.getDatasource();
    }

    public {
        #! The methods of the contained AbstractDatabase object that methodGate() forwards for any caller
        /** methodGate() forwards these methods for any code that holds the wrapper: they neither give the connection
            of the contained object nor run SQL or prepare a statement that the caller gives on it, take no SQL text
            and give no description object of a table (see @ref sqlutil_sandbox_connection_sql_text).  methodGate()
            forwards any other method (the methods that give the connection or run SQL that the caller gives, such as
            @ref SqlUtil::AbstractSqlUtilBase::getDatasource() "getDatasource()" and the \c tryExec*() methods, and the
            public methods of a driver's subclass) only for code that may take the connection: the check fails closed
            for a method that is not in this list (qore#8977; see getDatasource())

            @since %SqlUtil 3.11.0
        */
        const ForwardedMethods = {
            "beginTransaction": True, "callerMayUseConnection": True, "commit": True, "computeStatistics": True,
            "doDropSql": True, "dropFunctionIfExists": True, "dropProcedureIfExists": True,
            "dropSequenceIfExists": True, "dropTableIfExists": True, "dropTempTable": True, "dropViewIfExists": True,
            "features": True, "functionIterator": True, "get": True, "getCallerConnectionOwner": True,
            "getCurrentSchemaPhysicalSize": True, "getCurrentSequenceValue": True, "getDatasourceDesc": True,
            "getDatasourceOwner": True, "getDriverName": True, "getDriverOptionKeys": True,
            "getDropFunctionSqlIfExists": True, "getDropProcedureSqlIfExists": True, "getDropSchemaSql": True,
            "getDropSequenceSqlIfExists": True, "getDropTableSqlIfExists": True, "getFunction": True,
            "getMaterializedViewRefreshOptions": True, "getMaximumPrecision": True, "getNextSequenceValue": True,
            "getPhysicalSize": True, "getProcedure": True, "getSchemaPhysicalSize": True, "getSequence": True,
            "getSqlFromList": True, "getSqlIdentifier": True, "getTable": True, "getView": True,
            "isLockNotAvailable": True, "listFunctions": True, "listMaterializedViews": True, "listProcedures": True,
            "listSequences": True, "listTables": True, "listViews": True, "lockNotAvailableReleasesLocks": True,
            "makeSequence": True, "makeSequenceFromDescription": True, "procedureIterator": True, "rebuildIndex": True,
            "reclaimSpace": True, "refreshMaterializedView": True, "requiresScale": True, "rollback": True,
            "sequenceIterator": True, "supportsLockWait": True, "supportsMaterializedViews": True,
            "supportsPackages": True, "supportsSequences": True, "supportsTempTables": True, "supportsTypes": True,
            "supportsViewComments": True, "tableIterator": True, "usesDatasource": True, "viewIterator": True,
        };
    }

    #! executes a method on the contained AbstractDatabase object
    auto methodGate(string meth) {
        # methodGate() is library code that calls the method that the caller names: the methods of the contained
        # object that give the connection, or run SQL that the caller gives on it, check the frame of their caller,
        # which is this method then, so methodGate() makes the check itself for every method that is not in the
        # allow-list ForwardedMethods (qore#8977): it fails closed for a method that the list does not name; the
        # check is in this method itself, as it reads the frame of the method that calls it
        if (!ForwardedMethods{meth}) {
            *int owner = db.getCallerConnectionOwner();
            SandboxManager::checkSecretAccess(owner, "connection");
            if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
                sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                    SandboxManager::getCallerProgramId());
            }
            # a method that takes or gives SQL text, for code whose sandbox refuses SQL text: the method sees this
            # method, which is library code, as its caller, so the check is made here (qore#9135)
            if (SqlTextMethods{meth} && !SandboxManager::isCallerRawSqlAllowed()) {
                sqlutil_check_caller_sql_text(owner, NOTHING, SandboxManager::getImmediateCaller(),
                    sprintf("SQL text through %s()", meth));
            }
        }
        return call_object_method_args(db, meth, argv);
    }
}
}
