# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore AbstractSqlUtilBase class definition

/* AbstractSqlUtilBase.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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
#! base class for abstract SqlUtil classes
public class AbstractSqlUtilBase inherits Qore::Serializable {
    public {
        #! the modes of the @ref select_option_lock_wait "lock_wait" select option
        /** @since %SqlUtil 3.11.0
        */
        const LockWaitModes = {
            "nowait": True,
            "skip_locked": True,
            "wait": True,
        };
    }

    private {
        #! datasource description
        string dsdesc;
        #! option hash
        *hash<auto> opts;
        #! the connection to the database server
        transient AbstractDatasource ds;
        #! mutex for atomic actions
        transient Mutex l();
        #! the keys of the driver-specific options of the connection, once read (see getDriverOptionKeys())
        transient *list<string> driver_option_keys;
        #! the server version returned when the connection was opened, cleared on setDatasource()
        transient auto initial_server_version;
    }

    private:internal {
        # the ID of the Program whose code created the object (SandboxManager::getCallerProgramId()), or nothing if it
        # is unknown, which getDatasource() needs to refuse the connection to code restricted from database access that
        # did not create the object; it is never taken from serialized data: the code that deserializes an object owns
        # it
        transient *int ds_owner = SandboxManager::getCallerProgramId();

        # the ID of the Program whose code created the object, or nothing if it is unknown: it decides whether the
        # object was lent to the code that serializes it (qore#9385); unlike ds_owner, which the library hands on to
        # the objects that it creates for an object, it is set only here and in deserializeMembers(), as the code that
        # deserializes an object creates it (never from the data: see SerializedMembers), and nothing can change it
        transient *int ds_creator = SandboxManager::getCallerProgramId();
    }

    # assigs the object's members after deserialization
    private:internal deserializeMembers(hash<auto> members) {
        # the description of a table or a database in serialized data is the SQL that the library writes: code whose
        # sandbox refuses SQL text restores none (qore#9135)
        if (!SandboxManager::isCallerRawSqlAllowed()) {
            *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
            if (!caller.library || caller.restricted) {
                throw "DB-SANDBOX-ERROR", sprintf("code whose sandbox refuses SQL text cannot restore an object of "
                    "class %y from serialized data: its description is SQL that the library writes as it is "
                    "(SandboxManager::setRawSqlAllowed())", self.className());
            }
        }
        # create datasource
        hash<auto> dsh = remove members.ds;
        # must initialize transient members explicitly when "deserializeMembers()" is defined
        ds = sqlutil_get_ds(dsh);

        # load any dependent module
        AbstractDatabase::loadModule(ds);

        l = new Mutex();
        # the code that deserializes the object owns it, as it owns an object that it creates: the datasource that the
        # data describes is chosen under its own policy (sqlutil_get_ds())
        ds_owner = SandboxManager::getCallerProgramId();
        ds_creator = ds_owner;

        # only the members that serializeMembers() writes are taken from the data: the other members of this class are
        # the deserializing code's own, as data that code crafted could otherwise name another creator and so make its
        # own object look lent (qore#9385), and those of derived classes are restored by their own classes
        self += members{SerializedMembers};
    }

    #! The members that deserializeMembers() takes from serialized data as they are; it makes the datasource itself
    const SerializedMembers = ("dsdesc", "opts");

    # serializes the object's data to a hash
    private:internal hash<auto> serializeMembers(hash<auto> members) {
        return members + {
            # the creator decides whether the host's serializer applies for a restricted caller (qore#9385)
            "ds": sqlutil_ds(ds, ds_creator),
        };
    }

    #! creates the object; private constructor
    /** @param nds the AbstractDatasource for the connection to the database
        @param nopts a hash of options for the table creation string; see @ref SqlUtil::AbstractTable::TableOptions for common options; each driver can support additional driver-specific options

        @throw OPTION-ERROR invalid or unsupported option passed
        @throw DB-SANDBOX-ERROR code whose sandbox refuses SQL text creates an object of a class that sandboxed code
        declares (see @ref sqlutil_sandbox_subclasses)
        */
    private constructor(AbstractDatasource nds, *hash nopts) {
        # the methods of a table or database class write the SQL that the library runs as its own: code whose sandbox
        # refuses SQL text creates no object of a class that it declares itself (qore#9135); the classes of the
        # drivers are library code
        if (SandboxManager::isFromSandboxedProgram(self) && !SandboxManager::isCallerRawSqlAllowed()) {
            throw "DB-SANDBOX-ERROR", sprintf("code whose sandbox refuses SQL text cannot create an object of class "
                "%y, which code that a sandbox governs declares: the methods of a subclass of %y write the SQL that "
                "the library runs (SandboxManager::setRawSqlAllowed()); create an object of a class of a driver",
                self.className(), self instanceof AbstractTable ? "AbstractTable" : "AbstractDatabase");
        }
        opts = nopts;
        ds = nds;

        # ensure datasource is open and keep the initial server version for driver subclasses
        initial_server_version = ds.getServerVersion();
        dsdesc = AbstractSqlUtilBase::makeDatasourceDesc(ds);
    }

    #! copies the object with a fresh mutex so a copy never shares or destroys the original's lock (qore#9364)
    copy() {
        l = new Mutex();
    }

    #! returns the keys of the driver-specific options that apply to this connection, in the order they are applied
    /** The keys are read from the connection once for the object.

        @see getDatasourceDriverOptionKeys()

        @since SqlUtil 3.11.0
    */
    list<string> getDriverOptionKeys() {
        # read once: the real name of a generic driver's database takes calls of the driver, and a connection
        return driver_option_keys ?? (driver_option_keys = AbstractSqlUtilBase::getDatasourceDriverOptionKeys(ds));
    }

    #! returns the keys of the driver-specific options that apply to a connection, in the order they are applied
    /** Driver-specific options in a description (under a \c "driver" key) are keyed by the name of a native driver
        (see @ref SqlUtil::SqlUtilDrivers "SqlUtilDrivers"); a generic driver such as \c jdbc or \c odbc also
        applies the options of the native driver of the database it is connected to, which are followed by the options
        under its own name, so that these take precedence.  The database is identified by
        @ref Qore::SQL::AbstractDatasource::getDriverRealName() "AbstractDatasource::getDriverRealName()".

        For example, a \c jdbc connection to an Oracle database applies the options under \c "oracle" and then the
        options under \c "jdbc"; an \c oracle connection applies the options under \c "oracle" only.

        @param ds the datasource

        @return the keys of the driver-specific options in the order they are applied

        @since SqlUtil 3.11.0
    */
    static list<string> getDatasourceDriverOptionKeys(AbstractDatasource ds) {
        string drv = ds.getDriverName();
        # a native driver applies only its own options
        if (inlist(drv, SqlUtilDrivers)) {
            return (drv,);
        }
        string real = ds.getDriverRealName().lwr();
        *string family = DriverOptionFamilyKeys{(real =~ x/^([^ ]+)/)[0] ?? ""};
        return (family && family != drv) ? (family, drv) : (drv,);
    }

    #! returns the driver-specific value for the most specific of the given keys
    /** @param h a hash of values keyed by driver (ex: SQL for each driver)
        @param key_list the keys of the driver-specific options in the order they are applied (see
        getDriverOptionKeys()): the value under the last key that has one is returned

        @return the value under the last key of \a key_list that has a value in \a h, or no value if there is none

        @since SqlUtil 3.11.0
    */
    static auto getDriverValue(*hash<auto> h, list<string> key_list) {
        foreach string key in (reverse(key_list)) {
            if (exists h{key}) {
                return h{key};
            }
        }
    }

    #! returns a description of the datasource for messages, with the user name, password and database name masked
    /** @par Example:
        @code{.py}
# shows the driver, host and port; the user name, password and database name are shown as "****"
string desc = AbstractSqlUtilBase::makeDatasourceDesc(ds);
        @endcode

        @param ds the datasource to describe

        @return the description of the datasource as returned by
        @ref Qore::SQL::AbstractDatasource::getMaskedDescription() "AbstractDatasource::getMaskedDescription()":
        <tt><em>driver</em>:****</tt><tt>/</tt><tt>****</tt><tt>\@****[%<em>host</em>[:<em>port</em>]]</tt>; the user
        name, the password and the database name are never shown

        @note since %SqlUtil 3.11.0 the description shows no user name or database name (issue #6988); it is the same
        for all connections of a driver to a host and port, so it does not identify a connection, and neither do the
        names of the database data providers of the \c DbDataProvider module, which are this description; use
        makeDatasourceKey() for a key that does

        @see makeDatasourceKey()
    */
    static string makeDatasourceDesc(AbstractDatasource ds) {
        return ds.getMaskedDescription();
    }

    #! returns a key that identifies the connection of the datasource, for caches; never for messages
    /** @param ds the datasource

        @return a key made from the driver name, the user name, the database name, the host and the port of the
        datasource: <tt><em>driver</em>:<em>user</em>\@<em>db</em>[%<em>host</em>][:<em>port</em>]</tt>, where each
        <tt>\\</tt>, \c ":", \c "@" and \c "%" in the driver name, the user name, the database name and the host is
        escaped with a <tt>\\</tt>, so that two connections that differ in any of them never get the same key

        @note the key contains the user name and the database name, so it must not be shown in exception messages or
        logs; use makeDatasourceDesc() for messages

        @see makeDatasourceDesc()

        @since %SqlUtil 3.11.0
    */
    static string makeDatasourceKey(AbstractDatasource ds) {
        # each separator in a part is escaped, so that the key is never the same for two connections (issue #6988)
        string key = sprintf("%s:%s@%s", AbstractSqlUtilBase::escapeKeyPart(ds.getDriverName()),
            AbstractSqlUtilBase::escapeKeyPart(ds.getUserName()), AbstractSqlUtilBase::escapeKeyPart(ds.getDBName()));
        if (*string host = ds.getHostName()) {
            key += "%" + AbstractSqlUtilBase::escapeKeyPart(host);
        }
        if (*int port = ds.getPort()) {
            key += sprintf(":%d", port);
        }
        return key;
    }

    #! returns a part of a key of makeDatasourceKey() with each separator and escape character escaped
    private:internal static string escapeKeyPart(*string str) {
        return str ? regex_subst(str, "([\\\\:@%])", "\\\\$1", RE_Global) : "";
    }

    #! returns a name as an SQL identifier for the database
    /** A name that the database reads as one unquoted identifier, and that is not a reserved word, is returned as
        given, so the SQL generated for ordinary names is the same as before; any other name, such as one with
        spaces, quotes, semicolons, comment markers or other punctuation, is quoted as a delimited identifier with
        the rules of the database, each delimiter character in the name escaped, so that a name, wherever it comes
        from, can never change the SQL statement that it is part of; see @ref sql_identifiers

        @par Example:
        @code{.py}
# select "Order Date" from public.orders (on PostgreSQL)
string sql = "select " + table.getSqlIdentifier("Order Date") + " from " + table.getSqlName();
        @endcode

        @param name the name of a database object, such as a table, column, index, constraint, sequence or schema,
        without any schema prefix

        @return the name as an SQL identifier for the database: as given, or quoted and escaped

        @throw IDENTIFIER-ERROR the name cannot be an identifier on the database, such as an empty name, a name with
        a NUL character, or a name with a character that the database does not allow in an identifier, as a double
        quote on Oracle

        @note this base implementation, used only by a driver that does not implement identifier quoting, returns
        a name of ASCII letters, digits and underscores that does not start with a digit as given, and refuses any
        other name with \c IDENTIFIER-ERROR

        @since SqlUtil 3.11.0
    */
    string getSqlIdentifier(string name) {
        if (name =~ /\A[A-Za-z_][A-Za-z0-9_]*\z/) {
            return name;
        }
        AbstractSqlUtilBase::checkIdentifier(name, getDriverName());
        throw "IDENTIFIER-ERROR", sprintf("%s: the name %y is not a plain identifier, and the %y driver has no "
            "identifier quoting in SqlUtil", dsdesc, name, getDriverName());
    }

    #! Checks that a string can be given as a value in an SQL string literal
    /** @param v the string

        @throw VALUE-ERROR the string's encoding is invalid, or it has a NUL character; such a string is refused
        before any SQL is made with it

        @since SqlUtil 3.11.0
    */
    static checkSqlStringValue(string v) {
        try {
            # the conversion refuses a string whose encoding is invalid; a conversion to the same encoding would not
            # check it
            string check = convert_encoding(v, v.encoding() == "UTF-8" ? "UTF-16BE" : "UTF-8");
            remove check;
        } catch (hash<ExceptionInfo> ex) {
            throw "VALUE-ERROR", sprintf("a string given to an SQL string literal is not valid in its encoding (%s): "
                "%s: %s", v.encoding(), ex.err, ex.desc);
        }
        # checked after the encoding, as a search in a string with an invalid encoding raises another error
        if (v.find(chr(0)) >= 0) {
            throw "VALUE-ERROR", "a string with a NUL character cannot be given in an SQL string literal";
        }
    }

    #! Returns a standard SQL string literal of a string: in single quotes, with each single quote doubled
    /** checkSqlStringValue() first refuses a string whose encoding is invalid, which no function that doubles the
        quotes (neither a regular expression nor @ref Qore::replace() "replace()") processes reliably; the quotes are
        then doubled with @ref Qore::replace() "replace()"

        @param v the string

        @return the SQL string literal

        @throw VALUE-ERROR the string's encoding is invalid, or it has a NUL character

        @since SqlUtil 3.11.0
    */
    static string getSqlStringLiteral(string v) {
        AbstractSqlUtilBase::checkSqlStringValue(v);
        return "'" + replace(v, "'", "''") + "'";
    }

    #! checks that a name can be an identifier on any database
    /** @param name the name to check
        @param driver the name of the database driver for the exception message

        @throw IDENTIFIER-ERROR the name is empty or has a NUL character, which no database supported by SqlUtil
        allows in an identifier

        @since SqlUtil 3.11.0
    */
    static checkIdentifier(string name, string driver) {
        # the driver name, given by the caller: one that is not valid in its encoding is described (qore#9006)
        string drv = DataProvider::AbstractDataProvider::isEncodingInvalid(driver)
            ? DataProvider::AbstractDataProvider::getErrorName(driver)
            : driver;
        if (name == "") {
            throw "IDENTIFIER-ERROR", sprintf("%s: an empty name cannot be an SQL identifier", drv);
        }
        if (name.find(chr(0)) >= 0) {
            throw "IDENTIFIER-ERROR", sprintf("%s: the name \"%s\" has a NUL character (shown as \"\\0\"), "
                "which cannot be part of an SQL identifier", drv, replace(name, chr(0), "\\0"));
        }
    }

    #! returns a name of plain identifiers for SQL in a driver-independent implementation
    /** For SQL generated by driver-independent code, which does not know how the database quotes identifiers:
        a name of ASCII letters, digits, underscores and dollar signs that does not start with a digit or a dollar
        sign, optionally after a schema of the same form and a \c ".", is returned as given; drivers implement
        the methods that generate SQL with names that need quotes

        @param name the name of the database object, with an optional schema
        @param driver the name of the database driver for the exception message

        @return the name as given

        @throw IDENTIFIER-ERROR the name is not of plain identifiers

        @since SqlUtil 3.11.0
    */
    static string getPlainSqlName(string name, string driver) {
        if (name !~ /\A[A-Za-z_][A-Za-z0-9_$]*(?:\.[A-Za-z_][A-Za-z0-9_$]*)?\z/) {
            AbstractSqlUtilBase::checkIdentifier(name, driver);
            # the driver name, given by the caller: one that is not valid in its encoding is described (qore#9006)
            throw "IDENTIFIER-ERROR", sprintf("%s: the name %y is not a plain identifier, and the driver gives no "
                "SQL for it", DataProvider::AbstractDataProvider::isEncodingInvalid(driver)
                    ? DataProvider::AbstractDataProvider::getErrorName(driver)
                    : driver, name);
        }
        return name;
    }

    #! returns a name as a delimited identifier, with each closing delimiter in the name doubled
    /** For use by drivers implementing @ref getSqlIdentifier()

        @par Example:
        @code{.py}
# returns "\"a\"\"b\""
string id = AbstractSqlUtilBase::getDelimitedIdentifier("a\"b", "\"", "\"", "pgsql");
        @endcode

        @param name the name of the database object
        @param open the opening delimiter, such as \c "\"", \c "`" or \c "["
        @param close the closing delimiter, such as \c "\"", \c "`" or \c "]"; each occurrence in the name is
        doubled, as SQL escapes it in a delimited identifier
        @param driver the name of the database driver for the exception message

        @return the name as a delimited identifier

        @throw IDENTIFIER-ERROR the name is empty or has a NUL character (see @ref checkIdentifier())

        @since SqlUtil 3.11.0
    */
    static string getDelimitedIdentifier(string name, string open, string close, string driver) {
        AbstractSqlUtilBase::checkIdentifier(name, driver);
        return open + replace(name, close, close + close) + close;
    }

    #! validates options and converts each one to the type of its option
    /** @param err the exception code to throw
        @param ropt the option types, keyed by option name
        @param opt0 the options; on return, they have driver-specific options applied, each option converted to the
        type of its option, and no option without a value, in a hash that takes values of any type
        @param tag a description of the object for exception messages

        @throw err an unknown option, or an option value that cannot be converted to the type of its option
    */
    private validateOptionsIntern(string err, hash<auto> ropt, reference<hash<auto>> opt0, string tag) {
        # make sure driver-specific options take precedence over generic options
        list<string> dn = getDriverOptionKeys();
        # make sure types can be converted
        hash<auto> opt += opt0;
        AbstractDatabase::checkDriverOptions(\opt, dn);

        # check valid options and option value types
        foreach string k in (keys opt) {
            if (!exists opt{k}) {
                delete opt{k};
                continue;
            }

            if (!ropt.hasKey(k)) {
                throw err, sprintf("%s: unknown key %s; valid keys for %y: %y", tag,
                    DataProvider::AbstractDataProvider::getErrorName(k), self.className(), keys ropt);
            }

            AbstractSqlUtilBase::validateOptionIntern(err, ropt{k}, \opt{k}, k, tag);
        }
        # return the options as they are converted
        opt0 = opt;
    }

    private static validateOptionIntern(string err, string type, reference<auto> opt, string k, string tag) {
        switch (type) {
            case Type::Int: {
                if (opt.type() != type) {
                    if (!opt.intp())
                        throw err, sprintf("%s: key %y has type %y, expecting \"int\" (value: %s)", tag, k,
                            opt.type(), DataProvider::AbstractDataProvider::getErrorValue(opt));
                    opt = opt.toInt();
                }
                break;
            }
            case Type::Number: {
                if (opt.type() != type) {
                    if (!opt.intp())
                        throw err, sprintf("%s: key %y has type %y, expecting \"number\" (value: %s)", tag, k,
                            opt.type(), DataProvider::AbstractDataProvider::getErrorValue(opt));
                    opt = number(opt);
                }
                break;
            }
            case Type::Boolean: {
                if (opt.type() != type) {
                    if (!opt.intp())
                        throw err, sprintf("%s: key %y has type %y, expecting \"boolean\" (value: %s)", tag, k,
                            opt.type(), DataProvider::AbstractDataProvider::getErrorValue(opt));
                    opt = opt.toBool();
                }
                break;
            }
            case Type::String: {
                if (opt.type() != type) {
                    if (!opt.strp())
                        throw err, sprintf("%s: key %s has type %y, expecting \"string\" (value: %s)", tag,
                            DataProvider::AbstractDataProvider::getErrorName(k),
                            opt.type(), DataProvider::AbstractDataProvider::getErrorValue(opt));
                    opt = opt.toString();
                }
                break;
            }
            case "softstringlist": {
                softlist l = opt;
                foreach auto v in (l) {
                    if (v.typeCode() != NT_STRING)
                        throw err, sprintf("%s: key %y element %d/%d (first is 0) has type %y, expecting \"string\" "
                            "(value: %s)", tag, k, $#, l.size(), v.type(),
                            DataProvider::AbstractDataProvider::getErrorValue(opt));
                }

                opt = l;
                break;
            }
            case "stringhashlist": {
                softlist l = opt;
                foreach auto v in (l) {
                    switch (v.typeCode()) {
                        case NT_STRING:
                        case NT_HASH:
                            break;
                        default:
                            throw err, sprintf("%s: key %y element %d/%d (first is 0) has type %y, expecting "
                                "\"string\" or \"hash\" (value: %s)", tag, k, $#, l.size(), v.type(),
                                DataProvider::AbstractDataProvider::getErrorValue(opt));
                    }
                }

                opt = l;
                break;
            }
            case "softstringinthashlist": {
                softlist l = opt;
                for (int i = 0; i < l.size(); ++i) {
                    # a string that is an integer is a column number
                    if (l[i].typeCode() == NT_STRING && l[i].toInt() == l[i]) {
                        l[i] = l[i].toInt();
                    }
                    switch (l[i].typeCode()) {
                        case NT_INT:
                            if (l[i] < 1) {
                                throw err, sprintf("%s: key %y element %d/%d (first is 0) is %d, column numbers "
                                    "must be positive integers", tag, k, i, l.size(), l[i]);
                            }
                            break;
                        case NT_STRING:
                        case NT_HASH:
                            break;
                        default:
                            throw err, sprintf("%s: key %y element %d/%d (first is 0) has type %y, expecting "
                                "\"string\" or \"hash\" (value: %s)", tag, k, i, l.size(), l[i].type(),
                                DataProvider::AbstractDataProvider::getErrorValue(opt));
                    }
                }

                opt = l;
                break;
            }
            case "hash/list": {
                if (opt.typeCode() == NT_LIST) {
                    foreach auto v in (opt) {
                        if (v.typeCode() != NT_HASH)
                            throw err, sprintf("%s: key %y element %d/%d (first is 0) has type %y, expecting "
                                "\"hash\" (value: %s)", tag, k, $#, opt.size(), v.type(),
                                DataProvider::AbstractDataProvider::getErrorValue(opt));
                    }
                } else if (opt.typeCode() != NT_HASH)
                    throw err, sprintf("key %y requires type \"list\" or \"hash\" but type %y was passed (%s)", k,
                        opt.type(), DataProvider::AbstractDataProvider::getErrorValue(opt));
                break;
            }
            case "Tables": {
                if (!(opt instanceof Tables))
                    throw err, sprintf("%s: key %y has type %s, expecting class \"Tables\"", tag, k,
                        opt.typeCode() == NT_OBJECT ? sprintf("class \"%s\"", opt.className()) : sprintf("\"%s\"",
                        opt.type()));
                break;
            }

            case "SchemaForeignConstraintAlignment": {
                if (!(opt instanceof SchemaForeignConstraintAlignment)) {
                    throw err, sprintf("%s: key %y has type %s, expecting class \"SchemaForeignConstraintAlignment\"",
                        tag, k, opt.typeCode() == NT_OBJECT ? sprintf("class \"%s\"", opt.className())
                            : sprintf("\"%s\"", opt.type()));
                }
                break;
            }

            # no validation for NOTHING
            case Type::NothingType: break;

            case "code": if (opt.typeCode() == NT_CLOSURE || opt.typeCode() == NT_CALLREF)
                break;

            # throw an exception if the type is not supported
            default:
                if (opt.type() != type)
                    throw err, sprintf("key %s requires type %y but type %y was passed (%s)",
                        DataProvider::AbstractDataProvider::getErrorName(k), type, opt.type(),
                        DataProvider::AbstractDataProvider::getErrorValue(opt));
        }
    }

    #! Check input node for all hash keys - if it contains a key with whitespace in the beginning or at the end -> error
    private validateHashKeysForWhitespaces(auto node) {
        switch (node.typeCode()) {
            case NT_HASH: {
                    HashIterator it(node);
                    while (it.next()) {
                        # a key that is not valid in its encoding cannot be trimmed (trim() raised
                        # INVALID-ENCODING); the error of its description describes it (qore#9006)
                        if (!DataProvider::AbstractDataProvider::isEncodingInvalid(it.getKey())
                            && trim(it.getKey()) != it.getKey()) {
                            throw "VALIDATE-HASH-ERROR", sprintf("Key '%s' contains whitespaces at the end or in the "
                                "beginning.", it.getKey());
                        }
                        validateHashKeysForWhitespaces(it.getValue());
                    }
                }
                break;
            case NT_LIST:{
                    ListIterator it(node);
                    while (it.next()) {
                        validateHashKeysForWhitespaces(it.getValue());
                    }
                }
                break;
        } # switch
    }

    #! Returns True if the database supports the given mode of the @ref select_option_lock_wait "lock_wait" select option
    /** @param mode the mode: \c "nowait" (the statement fails at once if a row that it would lock is locked),
        \c "skip_locked" (the rows that are locked are skipped) or \c "wait" (the statement waits for a lock a given
        number of seconds); another value is no mode, for which this method returns @ref False

        @return True if the database supports the mode; support can depend on the version of the connected server

        @see
        - @ref select_option_lock_wait
        - isLockNotAvailable()
        - lockNotAvailableReleasesLocks()

        @since %SqlUtil 3.11.0
    */
    bool supportsLockWait(string mode) {
        return LockWaitModes{mode} ? supportsLockWaitImpl(mode) : False;
    }

    #! Returns True if the exception is the database's error for a lock that is not available
    /** That is the error of a locking select with the \c "nowait" or \c "wait" mode of the
        @ref select_option_lock_wait "lock_wait" select option that finds a row locked, or that waits for a lock until
        its time runs out

        @param ex the exception raised by the database driver

        @return True if the exception is the error of a lock that is not available, False if not, also for a driver
        that supports no @ref select_option_lock_wait "lock_wait" mode

        @since %SqlUtil 3.11.0
    */
    bool isLockNotAvailable(hash<ExceptionInfo> ex) {
        return isLockNotAvailableImpl(ex);
    }

    #! Returns True if a locking statement that failed because a lock was not available has released every lock that it took
    /** A locking select that fails with the error of a lock that is not available (see isLockNotAvailable()) can have
        locked rows before it reached the locked one; some databases release those locks when the statement fails,
        others keep them until the transaction ends.  If this method returns False, a caller must end the
        transaction (commit or roll back) before it waits for the locked row, or it could take part in a deadlock
        with the holder of that row.

        @return True if the database releases the locks of the failed statement, False if it keeps them until the
        transaction ends, or if the driver supports no @ref select_option_lock_wait "lock_wait" mode

        @since %SqlUtil 3.11.0
    */
    bool lockNotAvailableReleasesLocks() {
        return lockNotAvailableReleasesLocksImpl();
    }

    #! Returns True if the database supports the given mode of the @ref select_option_lock_wait "lock_wait" select option
    /** @param mode \c "nowait", \c "skip_locked" or \c "wait"

        @since %SqlUtil 3.11.0
    */
    private bool supportsLockWaitImpl(string mode) {
        return False;
    }

    #! Returns True if the exception is the database's error for a lock that is not available
    /** @since %SqlUtil 3.11.0
    */
    private bool isLockNotAvailableImpl(hash<ExceptionInfo> ex) {
        return False;
    }

    #! Returns True if a locking statement that failed because a lock was not available has released its locks
    /** @since %SqlUtil 3.11.0
    */
    private bool lockNotAvailableReleasesLocksImpl() {
        return False;
    }

    #! gets the underlying AbstractDatasource
    /** The code that holds this object gets its connection, whether it created the object or the host lent it to it
        (see @ref sqlutil_sandbox_connection_owner): lending an object of the library lends its connection.  Code that
        is restricted from database access (@ref Qore::PO_NO_DATABASE "PO_NO_DATABASE") gets the connection only of an
        object that it created; the code of the library that acts for its caller gets it.  What the code does with the
        connection is decided by its own policy: the functional domains of its %Program and the sandbox's policy of SQL
        text (@ref Qore::SandboxManager::setRawSqlAllowed() "SandboxManager::setRawSqlAllowed()"), which the core
        enforces on the connection

        @return the underlying datasource

        @throw PERMISSION-DENIED the calling code is restricted from database access, did not create this object and is
        not library code

        @since %SqlUtil 3.12.0 the restriction
    */
    Qore::SQL::AbstractDatasource getDatasource() {
        # the decision reads the frame of this method: the check is not in a helper (qore#8977); the immediate caller
        # is read only for code that is restricted from database access, as the check needs it only then
        *int owner = sqlutil_connection_owner(ds_owner, ds);
        if (SandboxManager::isCallerRestricted(DOM_DATABASE)) {
            sqlutil_check_database_restricted_access(owner, SandboxManager::getImmediateCaller(),
                SandboxManager::getCallerProgramId());
        }
        return ds;
    }

    #! Returns the owner of the object's connection for the calling code
    /** The calling code owns the connection unless it is restricted from database access; for such code, the object's
        owner does (see getDatasourceOwner() and @ref sqlutil_sandbox_connection_owner).  The library's methods that
        give the connection, or run SQL that the caller gives on it, decide the rule of database access with it

        @return the ID of the Program of the calling code if it is not restricted from database access (see
        @ref SqlUtil::sqlutil_connection_owner() "sqlutil_connection_owner()"), otherwise the ID of the owner's
        Program, or @ref nothing if it is unknown

        @since %SqlUtil 3.12.0
    */
    final *int getCallerConnectionOwner() {
        return sqlutil_connection_owner(ds_owner, ds);
    }

    #! Returns @ref True if the given datasource is this object's datasource
    /** It gives nothing that the caller does not have: the caller has the datasource that it compares.  Library code
        that decides whether two objects use the same connection uses it instead of getDatasource(), which code
        restricted from database access that did not create the object may not call

        @param other the datasource to compare with

        @return @ref True if \a other is the datasource of this object

        @note final: the library calls it on objects that its callers give with the datasource of another object, which
        a subclass would receive (qore#8977)

        @since %SqlUtil 3.12.0
    */
    final bool usesDatasource(AbstractDatasource other) {
        return ds == other;
    }

    #! Returns the ID of the Program whose code owns the object, to which getDatasource() gives the connection
    /** The owner is the code that created the object, or for an object that the library created on the connection of
        another object (a table of a database object, for example), the owner of that object.  The ID tells nothing
        more than which code the object belongs to; the library's objects that use the connection of an object that
        they are given (the mappers of @ref TableMapper, for example) take it as their own owner, so that they give
        code restricted from database access the connection only as the object does

        @return the ID of the owner's Program (see
        @ref Qore::SandboxManager::getCallerProgramId() "SandboxManager::getCallerProgramId()"), or @ref nothing if it
        is unknown

        @since %SqlUtil 3.12.0
    */
    final *int getDatasourceOwner() {
        return ds_owner;
    }

    #! Returns @ref True if the code that the library acts for may use this object's connection itself
    /** The library calls it before it runs SQL that its caller gives on this object's connection, or calls code of its
        caller with the connection, where the code of the library, not the caller, calls the methods that give the
        connection (as getDatasource() does when the caller calls it, the decision is about the code that the
        library acts for, the first caller outside the modules): such code may use the connection unless it is
        restricted from database access (see sqlutil_caller_owns_connection()); code restricted from database access
        may use it if it owns this object (see getDatasourceOwner()).  It tells the caller nothing but whether it may
        use the connection

        @return @ref True if the calling code may use this object's connection itself

        @since %SqlUtil 3.12.0
    */
    final bool callerMayUseConnection() {
        # the owner of this object or of its connection
        return sqlutil_caller_owns_object_connection(ds_owner, ds) || callerMayUseConnectionNotOwner();
    }

    # returns True if code that does not own this object or its connection may use the connection, which decides only
    # where the object has no datasource (sqlutil_caller_owns_connection() is True for every other caller that is not
    # restricted from database access): code with access of its own to the application's data
    # (sqlutil_caller_lacks_host_data_access() is True for restricted code, code that may not access a database and the
    # code of a tenant, code that mixes the code of several tenants included, see sqlutil_caller_is_tenant();
    # qore#8947) that may use the connection of an object that it does not own
    # (sqlutil_caller_may_take_unowned_connection(): not code restricted from external information, nor code of a
    # sandbox at the level of tenant isolation; qore#9322)
    private:internal bool callerMayUseConnectionNotOwner() {
        return !sqlutil_caller_lacks_host_data_access() && sqlutil_caller_may_take_unowned_connection();
    }

    #! Returns @ref True if the code that the library acts for may give SQL text to run on this object's connection
    /** Decides as @ref SqlUtil::sqlutil_caller_may_give_sql() "sqlutil_caller_may_give_sql()" does for this object's
        owner and connection (see @ref sqlutil_sandbox_sql_text): code of a tenant gives SQL text through an object
        that it may use the connection of (any object on a known connection, whether it created it or the host lent it
        to it, unless it is restricted from database access, in which case only one that it created).  It tells the
        caller nothing but whether it may give SQL text through this object

        @return @ref True if the calling code may give SQL text to run on this object's connection

        @since %SqlUtil 3.12.0
    */
    final bool callerMayGiveSql() {
        return sqlutil_caller_may_give_sql(ds_owner, ds);
    }

    #! Throws \c DB-SANDBOX-ERROR if the code that the library acts for may not give SQL text to run on this object's
    #! connection
    /** Decides as callerMayGiveSql() does, and raises the error of
        @ref SqlUtil::sqlutil_check_caller_sql() "sqlutil_check_caller_sql()"

        @param what what the caller gives, for the error message

        @throw DB-SANDBOX-ERROR the calling code may not give SQL text on this object's connection

        @since %SqlUtil 3.12.0
    */
    final nothing checkCallerSql(string what) {
        sqlutil_check_caller_sql(ds_owner, ds, what);
    }

    #! Throws \c DB-SANDBOX-ERROR if the code that the library acts for may not give SQL text to run on this object's
    #! connection, and returns whether it may use the connection itself (for the library)
    /** Decides as checkCallerSql() and then callerMayUseConnection() do, with one test of the owner of the connection
        for both, and none for code that may use the connection of an object that it does not own (the host's code): the
        library calls it before it runs SQL text that its caller gives on this object's connection (a request of
        @ref DbDataProvider::DbExecSqlDataProvider "DbExecSqlDataProvider", for example).  Code that no sandbox governs
        passes checkCallerSql(), and uses the connection as callerMayUseConnection() decides: unless it is restricted
        from database access, in which case only if it owns this object.  It tells the caller nothing but whether it may
        give SQL text and use the connection

        @param what what the caller gives, for the error message

        @return @ref True if the calling code may also use this object's connection itself (see
        callerMayUseConnection())

        @throw DB-SANDBOX-ERROR the calling code may not give SQL text on this object's connection

        @since %SqlUtil 3.12.0
    */
    final bool checkCallerSqlMayUseConnection(string what) {
        *bool owns;
        if (!SandboxManager::isSandboxed()) {
            # code that no sandbox governs (qore#9135): checkCallerSql() passes; callerMayUseConnection() decides, by
            # the rule of code that does not own the object first, which passes for the host's code without the owner
            # test; code restricted from database access uses only the connection of an object that it owns
            if (callerMayUseConnectionNotOwner()) {
                return True;
            }
            return sqlutil_caller_owns_object_connection(ds_owner, ds);
        }
        if (!sqlutil_caller_may_give_sql_intern(ds_owner, ds, \owns)) {
            sqlutil_throw_caller_sql(what);
        }
        if (!exists owns) {
            owns = sqlutil_caller_owns_object_connection(ds_owner, ds);
        }
        return owns || callerMayUseConnectionNotOwner();
    }

    # called before the owner of this object changes (qore#8947): AbstractTable refuses the change of a table that
    # shares description objects with another table, and shares none afterwards if it has description objects; other
    # objects have no description objects
    private ownerChanging(string meth) {
    }

    # gives an object that the library created on this object's connection this object's owner: the library calls it
    # on an object that it has just created on this object's connection, before the object is put in a table cache or
    # reaches any other code, so that code restricted from database access gets the connection of the new object only
    # if it owns this object (sqlutil_check_database_restricted_access()).  A subclass can call it, also one that
    # restricted code declared, so it changes only the owner of an object of this object's own connection: such a
    # subclass is created on a connection that its code holds, and gives an object of that connection only an owner
    # that it could give it itself
    final private passDatasourceOwner(AbstractSqlUtilBase obj) {
        if (obj.ds != ds) {
            throw "PERMISSION-DENIED", sprintf("the owner of an object of connection %y is not given to an object of "
                "another connection (%y)", dsdesc, obj.dsdesc);
        }
        if (obj.ds_owner !== ds_owner) {
            obj.ownerChanging("passDatasourceOwner");
        }
        obj.ds_owner = ds_owner;
    }

    # gives this object, which the library has just created on the connection of the given object, that object's owner
    # (see AbstractTable::getTable() and passDatasourceOwner()); as passDatasourceOwner(), only from an object of this
    # object's own connection
    final private takeDatasourceOwnerOf(AbstractSqlUtilBase src) {
        if (src.ds != ds) {
            throw "PERMISSION-DENIED", sprintf("the owner of an object of connection %y is not taken by an object of "
                "another connection (%y)", src.dsdesc, dsdesc);
        }
        if (src.ds_owner !== ds_owner) {
            ownerChanging("takeDatasourceOwnerOf");
        }
        ds_owner = src.ds_owner;
    }

    # creates an AbstractTable on this object's connection in this object's method context, so a table derived from a
    # lent object through the internal "datasource_of" option inherits lent_state from construction time even when
    # invoked from a static factory or a non-lent wrapper (qore#8774)
    final private:internal AbstractTable createTableOnDatasource(string nname, *hash<auto> opts) {
        string drv;
        string mn = AbstractDatabase::loadModule(ds, \drv);
        try {
            return call_function(mn + "::get_table", ds, nname, opts);
        } catch (hash<ExceptionInfo> ex) {
            rethrow "TABLE-DRIVER-ERROR", sprintf("%s: error retrieving AbstractTable object for driver %y: %s: %s",
                get_ex_pos(ex), drv, ex.err, ex.desc);
        }
    }

    # static trampoline inside AbstractSqlUtilBase's class context so AbstractTable::getTable() can dispatch to
    # createTableOnDatasource() on any AbstractSqlUtilBase sibling (such as AbstractDatabase); requires the caller to
    # present the matching datasource so no untrusted subclass can mint tables on a lent object's hidden datasource
    final private static AbstractTable createTableFromSource(AbstractSqlUtilBase owner_src, AbstractDatasource nds,
            string nname, *hash<auto> opts) {
        if (!owner_src.usesDatasource(nds)) {
            throw "TABLE-ERROR", sprintf("the internal option \"datasource_of\" gives an object of another "
                "connection than the table %y", nname);
        }
        return owner_src.createTableOnDatasource(nname, opts);
    }

    #! returns the database driver name
    string getDriverName() {
        return ds.getDriverName();
    }

    #! returns a descriptive string for the datasource, with the user name, password and database name masked
    /** @return the description of the datasource as returned by makeDatasourceDesc(); it shows no user name,
        password or database name (since %SqlUtil 3.11.0, issue #6988)
    */
    string getDatasourceDesc() {
        return dsdesc;
    }
}
}
