# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore DbDataProviderBase class definition

/** DbDataProviderBase.qc Copyright 2019 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DbDataProvider module
public namespace DbDataProvider {
#! The database data provider base class
public class DbDataProviderBase inherits AbstractDataProvider {
    private:internal {
        # the database object, if required; private:internal, as a subclass that put a database object that it was lent
        # in place of one of its own would act on the lent object's connection with the decisions taken for its own
        # (qore#8977): subclasses read it with getDatabaseObject(), and set it once with setDatabaseObject()
        AbstractDatabase db;
    }

    private {

        #! Constructor options
        const ConstructorOptions = {
            "datasource": <DataProviderOptionInfo>{
                "display_name": "Datasource",
                # a connection string holds the password of the database (qore#9297)
                "sensitive": True,
                "short_desc": "The datasource connection string to use (or an 'AbstractDatasource' object)",
                "type": (
                    AbstractDataProviderType::get(StringType),
                    AbstractDataProviderType::get(new Type("AbstractDatasource")),
                ),
                "desc": "The datasource connection string or `AbstractDatasource` object",
                "required": True,
            },
        };

        #! Mapper runtime key info; see details below
        /** The DbDataProvider class supports the following create option:
            - \c sequence: names the DB sequence that will be used to populate the field
            - \c sequence_currval: names the DB sequence that will be used to populate the field; the current value of
              the sequence is used; will not increment the sequence
        */
        const MapperKeyInfo = Mapper::MapperKeyInfo + {
            "sequence": <MapperRuntimeKeyInfo>{
                "desc": "names the DB sequence that will be used to populate the field",
                "value_type": "string",
                "unique_roles": "*",
                "returns_type": "int",
            },
            "sequence_currval": <MapperRuntimeKeyInfo>{
                "desc": "names the DB sequence that will be used to populate the field; the current value of the "
                    "sequence is used; will not increment the sequence",
                "value_type": "string",
                "unique_roles": "*",
                "returns_type": "int",
            },
        };
    }

    private:internal {
        #! Lookup to get an abstract datasource from a name
        static *code datasource_lookup;

        #! Lookup to get an abstract table from a datasource and a name
        static *code table_lookup;
    }

    #! creates the object
    constructor(AbstractDatasource ds, *hash<auto> opts, *LoggerInterface logger) : AbstractDataProvider(logger) {
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        db = AbstractDatabase::getDatabase(ds, opts);
    }

    #! creates the object
    constructor(AbstractDatabase db, *LoggerInterface logger) : AbstractDataProvider(logger) {
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        self.db = db;
    }

    #! Creates the object from constructor options
    constructor(hash<auto> options, *LoggerInterface logger) : AbstractDataProvider(logger) {
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
        *hash<auto> copts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        AbstractDatasource ds;
        if (copts.datasource instanceof AbstractDatasource) {
            ds = copts.datasource;
        } else {
            ds = getDatasource(copts.datasource);
        }
        db = AbstractDatabase::getDatabase(ds);
    }

    #! Creates the object with the given logger
    constructor(*LoggerInterface logger) : AbstractDataProvider(logger) {
        # a subclass that sandboxed code declares runs SQL of its own as the library's (qore#9135)
        SqlUtil::sqlutil_check_sql_object_class(self);
    }

    #! Returns @ref True if the data provider supports transaction management
    /** @return @ref True if the data provider supports transaction management, in which case commit() or rollback()
        must be called to flush or discard data written to the data provider
    */
    bool requiresTransactionManagement() {
        return True;
    }

    #! Returns the database object of the provider (for subclasses)
    /** @return the database object that the provider was created with, if any

        @since DbDataProvider 2.6
    */
    final private *AbstractDatabase getDatabaseObject() {
        return db;
    }

    #! Sets the database object of a provider that was created without one (for the constructors of subclasses)
    /** @param new_db the database object of the provider

        @throw DB-PROVIDER-ERROR the provider already has a database object: it is not replaced

        @since DbDataProvider 2.6
    */
    final private setDatabaseObject(AbstractDatabase new_db) {
        if (db) {
            throw "DB-PROVIDER-ERROR", sprintf("data provider %y already has a database object; it is not replaced",
                self.className());
        }
        db = new_db;
    }

    #! Begins a transaction in the datasource
    /**
        @see:
        - commit()
        - rollback()

        @since DbDataProvider 1.0.1
    */
    beginTransaction() {
        db.beginTransaction();
    }

    #! Commits any transaction in progress in the datasource
    /**
        @see:
        - beginTransaction()
        - rollback()
    */
    commit() {
        db.commit();
    }

    #! Rolls back any transaction in progress in the datasource
    /**
        @see:
        - beginTransaction()
        - commit()
    */
    rollback() {
        db.rollback();
    }

    #! Returns @ref True if the current thread is in a transaction
    /** @return @ref True if the current thread is in a transaction
    */
    private bool currentThreadInTransactionImpl() {
        return db.getDatasource().currentThreadInTransaction();
    }

    #! Returns custom data mapper runtime keys
    /** @return custom data mapper runtime keys
    */
    *hash<string, hash<MapperRuntimeKeyInfo>> getMapperRuntimeKeys() {
        hash<string, hash<MapperRuntimeKeyInfo>> rv = MapperKeyInfo;
        rv.sequence.handler = \doSequenceKey();
        rv.sequence_currval.handler = \doSequenceCurrvalKey();
        return rv;
    }

    #! Processes the \c sequence runtime key in mappers as a mapper key handler
    int doSequenceKey(string sequence_name, hash<auto> ctx, *reference<bool> missing_input) {
        on_error rethrow $1.err, sprintf("%s (mapper 'sequence' error; sequence: %y)", $1.desc, sequence_name);
        return db.getNextSequenceValue(sequence_name);
    }

    #! Processes the \c sequence_currval runtime key in mappers as a mapper key handler
    int doSequenceCurrvalKey(string sequence_name, hash<auto> ctx, *reference<bool> missing_input) {
        on_error rethrow $1.err, sprintf("%s (mapper 'sequence_currval' error; sequence: %y)", $1.desc, sequence_name);
        return db.getCurrentSequenceValue(sequence_name);
    }

    #! Throws \c DB-SANDBOX-ERROR if a sandbox restricts the caller, who cannot give SQL text (qore#6578)
    /** Uses Qore::SandboxManager::isRestricted(), which also sees a sandbox under a policy barrier: SQL text is I/O
        that the sandbox does not control, so a sandbox that allows uncontrolled APIs (ex: one that a host attaches
        for resource limits only) does not restrict it.  It does not know the connection, so it refuses a tenant whose
        sandbox does not allow uncontrolled APIs also on a connection of its own: code that knows the connection uses
        checkRawSqlAllowed(string, AbstractDatasource) instead.  Code whose sandbox refuses SQL text
        (@ref Qore::SandboxManager::setRawSqlAllowed() "SandboxManager::setRawSqlAllowed()") gives none either
        (qore#9135)

        @param what what the caller gives, for the error message

        @throw DB-SANDBOX-ERROR a sandbox governs the caller, or refuses it SQL text

        @since DbDataProvider 2.5
    */
    static checkRawSqlAllowed(string what) {
        if (SandboxManager::isRestricted()) {
            throw "DB-SANDBOX-ERROR", sprintf("code that a sandbox governs cannot give %s: it is SQL text, which "
                "the database runs as it is", what);
        }
        # code whose sandbox refuses SQL text, decided by the one rule of SQL text (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            sqlutil_check_caller_sql(NOTHING, NOTHING, what);
        }
    }

    #! Throws \c DB-SANDBOX-ERROR if the caller may not give SQL text to run on the given connection
    /** For a datasource that the calling code gives the library itself (such as to the constructor of a record
        iterator): code of a tenant gives SQL text on it, as it could run it on the datasource itself; other restricted
        code gives none (qore#6578, qore#9135); see
        @ref SqlUtil::sqlutil_check_caller_sql() "sqlutil_check_caller_sql()" and @ref sqlutil_sandbox_sql_text

        @param what what the caller gives, for the error message
        @param ds the connection that the SQL text would run on

        @throw DB-SANDBOX-ERROR the caller may not give SQL text on \a ds

        @since DbDataProvider 2.6
    */
    static checkRawSqlAllowed(string what, AbstractDatasource ds) {
        # a datasource that the calling code gives the library itself: the caller's own (qore#9135)
        sqlutil_check_caller_sql(SandboxManager::getCallerProgramId(), ds, what);
    }

    #! Throws an exception if the calling code may not run SQL text that it gives on the database object's connection
    /** Code of a tenant gives SQL text through a database object whose connection it may use: any database object that
        it holds, whether it created it or the host lent it to it, unless it is restricted from database access, in
        which case only one that it created (\c DB-SANDBOX-ERROR, see
        @ref SqlUtil::AbstractSqlUtilBase::checkCallerSql() "AbstractSqlUtilBase::checkCallerSql()"); other restricted
        code gives none (qore#6578), code whose sandbox refuses SQL text gives none (qore#9135), and other code that the
        library acts for gives it only on the connection of a database object that it may use (\c PERMISSION-DENIED, see
        @ref SqlUtil::AbstractSqlUtilBase::callerMayUseConnection() "AbstractSqlUtilBase::callerMayUseConnection()":
        code restricted from database access may use only the connection of a database object that it owns): SQL text
        runs on the connection as it is, with every table of the connection, as
        @ref SqlUtil::AbstractDatabase::tryExecRaw() "AbstractDatabase::tryExecRaw()" would run it.  Every provider of
        the module that calls it has a database object; one without (a subclass that sets none) knows no connection that
        the caller may use, and refuses SQL text of a tenant (fails closed)

        @param what what the caller gives, for the error message

        @throw DB-SANDBOX-ERROR the caller may not give SQL text on the connection
        @throw PERMISSION-DENIED the calling code is restricted from database access and does not own the database
        object

        @since DbDataProvider 2.6
    */
    final private checkSqlOnConnection(string what) {
        *AbstractDatabase d = db;
        if (!d) {
            # no connection that the caller may use: fails closed for a tenant, and for restricted code (qore#6578)
            sqlutil_check_caller_sql(NOTHING, NOTHING, what);
            return;
        }
        # the rule of SQL text and the use of the connection (qore#9135), with one owner test for both checks
        if (!d.checkCallerSqlMayUseConnection(what)) {
            throw "PERMISSION-DENIED", sprintf("code that is restricted from database access and does not own the "
                "database object of %y cannot give %s: it is SQL text, which runs on the connection as it is",
                d.getDatasourceDesc(), what);
        }
    }

    #! Returns a table description hash from a field description
    /** @throw TABLE-DESC-ERROR error in table description
        @throw DB-SANDBOX-ERROR an index column is not a field (it would be written into the SQL as an expression), and
        the caller may not give SQL text on the connection (see checkRawSqlAllowed(string, AbstractDatasource))
        @throw PERMISSION-DENIED an index column is not a field, and the calling code may not use the connection of the
        database object (see checkSqlOnConnection(); since DbDataProvider 2.6)
        @throw DB-SANDBOX-ERROR an index has a predicate (\c where) or a driver block (\c driver), and the caller's
        sandbox refuses it SQL text (see @ref SqlUtil::sqlutil_check_caller_sql_fragment()
        "sqlutil_check_caller_sql_fragment()"; since DbDataProvider 2.6)
    */
    hash<auto> makeTableDesc(string name, hash<string, AbstractDataField> fields, *hash<auto> opts) {
        hash<string, hash<GenericColumnInfo>> cols = map {$1.key: getColumnDesc(db, $1.value, opts)},
            fields.pairIterator();

        hash<auto> tdesc += {
            "columns": cols,
        };
        # process PK
        if (opts.primary_key) {
            foreach auto cname in (opts.primary_key) {
                if (cname.typeCode() != NT_STRING) {
                    throw "TABLE-DESC-ERROR", sprintf("table %y primary key column value %d/%d (starting from 1) is "
                        "type %y; expecting \"string\"", name, $# + 1, opts.primary_key.size(), name.type());
                }
                if (!fields{cname}) {
                    throw "TABLE-DESC-ERROR", sprintf("table %y primary key column %y is not present in the input "
                        "field description; known fields: %y", name, cname, keys fields);
                }
            }
            string pk_name = opts.primary_key_name ?? sprintf("pk_%s", name);
            tdesc.primary_key = {
                "name": pk_name,
                "columns": opts.primary_key,
            };
        }
        # process indexes
        if (opts.indexes) {
            # an index column that is not a column is written into the SQL as an expression (qore#6578), which code
            # of a tenant gives only on the connection of a database object that it owns (qore#8977)
            # the predicate (where) and the driver block of an index are written into the SQL as they are and have no
            # structured form: code whose sandbox refuses SQL text gives neither (qore#9135); the table is set up by
            # this module, which SqlUtil does not check as library code, so the check is made here, and with no
            # caller: as for an index expression, no caller of this method is exempt (the immediate caller of a
            # subclass's createChildProviderImpl() is the DataProvider module, which acts for the code of the subclass)
            bool check_sql = !SandboxManager::isCallerRawSqlAllowed();
            foreach hash<auto> ix in (opts.indexes.pairIterator()) {
                if (ix.value.typeCode() != NT_HASH) {
                    continue;
                }
                foreach auto col in (ix.value.columns) {
                    if (col.typeCode() != NT_STRING || !fields{col}) {
                        checkSqlOnConnection(sprintf("the index expression %y of index %y (an index column must be a "
                            "field)", col, ix.key));
                    }
                }
                if (check_sql) {
                    if (exists ix.value.where) {
                        sqlutil_check_caller_sql_fragment(NOTHING, "index_where", ix.value.where, NOTHING,
                            sprintf("the predicate %y of index %y", ix.value.where, ix.key));
                    }
                    if (exists ix.value.driver) {
                        sqlutil_check_caller_sql_fragment(NOTHING, "index_driver", ix.value.driver, NOTHING,
                            sprintf("the \"driver\" key of index %y", ix.key));
                    }
                }
            }
            tdesc.indexes = opts.indexes;
        }
        # process foreign_constraints
        if (opts.foreign_constraints) {
            tdesc.foreign_constraints = opts.foreign_constraints;
        }

        return tdesc;
    }

    #! Returns a column description hash for a field
    static hash<GenericColumnInfo> getColumnDesc(AbstractDatabase db, AbstractDataField field, *hash<auto> opts) {
        AbstractDataProviderType type = field.getType();
        hash<GenericColumnInfo> col({
            "default_value": field.getDefaultValue(),
            "notnull": !field.isAssignableFrom(Reflection::NothingType),
        });

        string type_name = type.getName();
        switch (type.getBaseTypeCode()) {
            case NT_INT:
                type_name = "integer";
                break;

            case NT_STRING:
                if (*int size = field.getType().getOptionValue("string.max_size_chars")) {
                    col.size = size;
                }
                break;

            case NT_NUMBER:
                if (db.requiresScale()) {
                    col.size = db.getMaximumPrecision();
                    col.scale = col.size / 3;
                }
                break;
        }
        col.qore_type = type_name;

        # add field description as a comment if possible
        if (*string desc = field.getDescription()) {
            col.comment = desc;
        }
        return col;
    }

    #! Sets the datasource lookup
    /** The lookup is called with the name of a datasource and returns the datasource; it runs for the code that asks
        for the datasource, governed by that code's sandbox, if any.  A datasource that the lookup creates when it is
        called is therefore the choice of that code: if a sandbox that does not allow raw datasources governs it, the
        datasource is refused when it opens (see @ref sandbox_raw_datasources), also later for other code if the
        lookup keeps it.  A lookup for such code returns datasources or pools that the host created beforehand, or
        creates them from a @ref Qore::SQL::DatasourceCreatorSnapshot "DatasourceCreatorSnapshot" or a
        @ref Qore::SQL::DatasourceCreatorProof "DatasourceCreatorProof" that the host created beforehand (see
        @ref sandbox_raw_datasource_host_duties)

        The lookup chooses the datasource that every caller, the host included, gets for a name, and so where the
        caller's data goes: it is set or removed only by code that may take the connection of an object that it does
        not own (see @ref SqlUtil::sqlutil_check_connection_callback_registration()
        "sqlutil_check_connection_callback_registration()"), and getDatasource() and getTable() do not call a lookup
        whose code is restricted (\c PERMISSION-DENIED; see @ref SqlUtil::sqlutil_check_connection_callback_code()
        "sqlutil_check_connection_callback_code()") (since DbDataProvider 2.8)

        @param datasource_lookup the lookup, with the signature <tt>AbstractDatasource sub (string name)</tt>, or
        @ref nothing to remove it (since DbDataProvider 2.8)

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is restricted or acts for restricted code, or a
        sandbox governs it and the lookup is the code of a sandboxed %Program; or the calling code may not take the
        connection of an object that it does not own (code restricted from external information or from database
        access, with or without a sandbox, code of a tenant or of a sandbox of tenant isolation; since DbDataProvider
        2.8)
    */
    static setDatasourceLookup(*code datasource_lookup) [dom=PROCESS_CONTROL] {
        # the lookup is process-wide and gives every caller's datasources (qore#6747); code that a trusted (governed)
        # sandbox governs sets only one with no code or provenance of a sandbox (qore#7838)
        DataProvider::checkSharedRegistrationOf("DbDataProvider configuration", "datasource lookup", "",
            datasource_lookup, !exists datasource_lookup);
        # it chooses the datasources of every caller: only for code that may take the connection of an object that it
        # does not own (qore#9385)
        SqlUtil::sqlutil_check_connection_callback_registration("DbDataProvider configuration", "datasource lookup",
            !exists datasource_lookup);
        DbDataProviderBase::datasource_lookup = datasource_lookup;
    }

    #! Sets the table lookup
    /** The lookup is called with a datasource name (or an @ref Qore::SQL::AbstractDatasource "AbstractDatasource")
        and a table name and returns the table (see getTable()); like the datasource lookup (see
        setDatasourceLookup()), it runs for the code that asks for the table, also for restricted code and code
        restricted from database access, governed by that code's sandbox, if any.

        Registering a table lookup lends such code every table object that the lookup returns for it:
        - the code reads and writes the table through the object, as through any table object that it holds
        - a table object that the host created beforehand is one that the code was given, so the code may also use it
          in a query of another table of its connection that it holds (a join, an \c in_select sub-select, the source
          of an insert-select; see @ref SqlUtil::AbstractTable::getSubtableFromObject()
          "AbstractTable::getSubtableFromObject()"); an object that the lookup creates when it is called for such code
          is not one that the code was given
        - a table object that the lookup returns for such code and that the code does not own gives it no connection
          (@ref SqlUtil::AbstractSqlUtilBase::getDatasource() "AbstractSqlUtilBase::getDatasource()"), nor any SQL or
          statement of its own on the connection (the \c tryExec*() and \c getStatement*() methods of
          @ref SqlUtil::AbstractTable "AbstractTable"); only a table object that the code owns
          (@ref SqlUtil::AbstractSqlUtilBase::getDatasourceOwner() "AbstractSqlUtilBase::getDatasourceOwner()") gives
          it the connection

        A lookup that serves such code therefore returns only the tables that the code may use; it can tell such code
        from the host's own (@ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()" and
        @ref Qore::SandboxManager::isCallerRestricted() "SandboxManager::isCallerRestricted()").

        @param table_lookup the lookup, with the signature
        <tt>AbstractTable sub (auto datasource, string table)</tt>, where \a datasource is the datasource name or the
        @ref Qore::SQL::AbstractDatasource "AbstractDatasource" given to getTable(), or @ref nothing to remove it
        (since DbDataProvider 2.8)

        @throw DATA-PROVIDER-REGISTRATION-DENIED the calling code is restricted or acts for restricted code, or a
        sandbox governs it and the lookup is the code of a sandboxed %Program; or the calling code may not take the
        connection of an object that it does not own (code restricted from external information, with or without a
        sandbox, code restricted from database access, code of a tenant or of a sandbox of tenant isolation; see
        @ref SqlUtil::sqlutil_check_connection_callback_registration()
        "sqlutil_check_connection_callback_registration()"; since DbDataProvider 2.8): the lookup is called with the
        datasources of every caller

        @note getTable() does not call a lookup whose code is restricted (\c PERMISSION-DENIED; see
        @ref SqlUtil::sqlutil_check_connection_callback_code() "sqlutil_check_connection_callback_code()"; since
        DbDataProvider 2.8): getTable(AbstractDatasource, string) would give it the caller's datasource, and
        getTable(string, string), which gives it only the names, would let it choose the table, and so the connection,
        that the caller gets
    */
    static setTableLookup(*code table_lookup) [dom=PROCESS_CONTROL] {
        # the lookup is process-wide and gives every caller's tables (qore#6747, qore#7838)
        DataProvider::checkSharedRegistrationOf("DbDataProvider configuration", "table lookup", "", table_lookup,
            !exists table_lookup);
        # it is called with the datasources that every caller gives getTable(): only for code that may take the
        # connection of an object that it does not own (qore#9385)
        SqlUtil::sqlutil_check_connection_callback_registration("DbDataProvider configuration", "table lookup",
            !exists table_lookup);
        DbDataProviderBase::table_lookup = table_lookup;
    }

    #! Returns the given AbstractDatasource object
    static AbstractDatasource getDatasource(AbstractDatasource ds) {
        return ds;
    }

    #! Returns an AbstractDatasource object from the given string
    /** @param ds_string the name of a datasource that the datasource lookup gives, or a connection string

        @throw PERMISSION-DENIED the calling code gives a connection string and is restricted from the \c DATABASE
        domain (@ref Qore::PO_NO_DATABASE "PO_NO_DATABASE"); a name that the datasource lookup gives is allowed (since
        DbDataProvider 2.5)
        @throw DATASOURCE-ACCESS-DENIED the calling code gives a connection string and a sandbox that does not allow
        raw datasources governs it (see @ref sandbox_raw_datasources); a name that the datasource lookup gives is
        allowed, and the datasource that the lookup returns is checked when it opens (see setDatasourceLookup())
    */
    static AbstractDatasource getDatasource(string ds_string) {
        # read once: the lookup that is checked is the one that is called (qore#9385)
        *code lookup = datasource_lookup;
        if (lookup && (ds_string !~ /:/)) {
            # the lookup chooses the caller's datasource: never if its code is restricted (qore#9385)
            SqlUtil::sqlutil_check_connection_callback_code(lookup, "DbDataProvider datasource lookup");
            return lookup(ds_string);
        }
        # a connection string opens a connection of its own: code restricted from the DATABASE domain uses only the
        # datasources that the host provides, also through other module code, a closure or a callback (qorus#856,
        # qore#6257)
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            throw "PERMISSION-DENIED", "code that is restricted from the DATABASE domain cannot open a database "
                "connection from a connection string or configuration; use a datasource that the host provides";
        }
        # code that a sandbox governs chooses a connection target only if its sandbox allows raw datasources: an early,
        # clear error; the check when the datasource connects is the boundary (qore#8320)
        if (!SandboxManager::isRawDatasourceCreationAllowed()) {
            throw "DATASOURCE-ACCESS-DENIED", "the calling code may not choose the connection target of a "
                "datasource (its sandbox does not allow raw datasources); use a datasource that the host provides";
        }
        return new Datasource(ds_string);
    }

    #! Returns an AbstractTable object from the given datasource and table strings
    static AbstractTable getTable(string ds_string, string table_string) {
        # read once: the lookup that is checked is the one that is called (qore#9385)
        *code lookup = table_lookup;
        if (lookup && (ds_string !~ /:/)) {
            # the lookup gets only the names, but chooses the table, and so the connection, that the caller gets: never
            # if its code is restricted (qore#9385)
            SqlUtil::sqlutil_check_connection_callback_code(lookup, "DbDataProvider table lookup");
            return lookup(ds_string, table_string);
        }
        AbstractDatasource ds = DbDataProvider::getDatasource(ds_string);
        return AbstractTable::getTable(ds, table_string);
    }

    #! Returns an AbstractTable object from the given datasource and table arguments
    static AbstractTable getTable(AbstractDatasource ds, string table_string) {
        # read once: the lookup that is checked is the one that is called (qore#9385)
        *code lookup = table_lookup;
        if (lookup) {
            # the lookup gets the caller's datasource: never if its code is restricted (qore#9385)
            SqlUtil::sqlutil_check_connection_callback_code(lookup, "DbDataProvider table lookup");
            return lookup(ds, table_string);
        }
        return AbstractTable::getTable(ds, table_string);
    }
}
}
