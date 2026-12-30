/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    DBI.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_DBI_H
#define _QORE_DBI_H

#include <qore/QoreValue.h>

#include <string>

#ifndef _WIN32
#include <sys/socket.h>
#endif

//! @file DBI.h describes Qore's DBI interface for writing database drivers

// DBI Driver capabilities
#define DBI_CAP_NONE                     0         //!< no capabilities
#define DBI_CAP_TIME_ZONE_SUPPORT        (1 << 0)  //!< supports time zones in date/time values
#define DBI_CAP_CHARSET_SUPPORT          (1 << 1)  //!< support tagging/converting character encoding in strings
#define DBI_CAP_TRANSACTION_MANAGEMENT   (1 << 2)  //!< supports transaction management (commit/rollback)
#define DBI_CAP_STORED_PROCEDURES        (1 << 3)  //!< supports calling stored procedures/functions
#define DBI_CAP_LOB_SUPPORT              (1 << 4)  //!< supports large objects in binding and retrieving
#define DBI_CAP_BIND_BY_VALUE            (1 << 5)  //!< supports bind by value
#define DBI_CAP_BIND_BY_PLACEHOLDER      (1 << 6)  //!< supports or requires placeholder buffer specifications for output variables
#define DBI_CAP_HAS_EXECRAW              (1 << 7)  //!< provides the Datasource::execRaw() method (set automatically by the Qore library)
#define DBI_CAP_HAS_STATEMENT            (1 << 8)  //!< supports the SQLStatement class (set automatically by the Qore library)
#define DBI_CAP_HAS_SELECT_ROW           (1 << 9)  //!< provides a native selectRow() method (set automatically by the Qore library)
#define DBI_CAP_HAS_NUMBER_SUPPORT       (1 << 10) //!< supports arbitrary-precision numeric support for binding and retrieving values; if this is not true then any QoreNumberNode bind arguments will be converted to floats before binding
#define DBI_CAP_HAS_OPTION_SUPPORT       (1 << 11) //!< supports the new driver option API (set automatically by the Qore library)
#define DBI_CAP_SERVER_TIME_ZONE         (1 << 12) //!< supports automatically converting date/time values to the server's presumed time zone (can be set with options) and tagging date/time values with the same; this is independent from the client's current time zone setting
#define DBI_CAP_AUTORECONNECT            (1 << 13) //!< supports automatically/transparently reconnecting to the server if the connection is lost while not in a transaction
#define DBI_CAP_EVENTS                   (1 << 14) //!< supports DBI events
#define DBI_CAP_HAS_DESCRIBE             (1 << 15) //!< supports the describe API
#define DBI_CAP_HAS_ARRAY_BIND           (1 << 16) //!< supports binding arrays by value for bulk DML operations
#define DBI_CAP_HAS_RESULTSET_OUTPUT     (1 << 17) //!< supports the "resultset" placeholder buffer specification
#define DBI_CAP_OPTION_PASSTHRU          (1 << 18) //!< supports all options; all options are passed through to the driver
#define DBI_CAP_HAS_TYPED_SELECT         (1 << 19) //!< provides native typed select APIs (set automatically by the Qore library)
#define DBI_CAP_HAS_COLUMNAR_SELECT      (1 << 20) //!< provides native columnar select/fetch APIs (set automatically by the Qore library)
#define DBI_CAP_HAS_BULK_LOAD            (1 << 21) //!< provides the native bulk-load API (set automatically by the Qore library)
//! the driver makes no network connection: its connections reach local resources only, which it checks itself
/** A driver whose connections reach no network destination (an embedded database in a local file, for example)
    declares this capability; the Qore library then does not ask it for the destinations of its connections when the
    code that chose a connection is governed by a sandbox that restricts network or filesystem access (see
    @ref QDBI_METHOD_GET_CONNECT_TARGETS), and the driver checks the files that it opens itself
    (qore_dbi_check_connect_path())

    @since %Qore 3.0
*/
#define DBI_CAP_LOCAL_ONLY               (1 << 22)
//! the database name of the driver can hold credentials
/** A driver whose database name can be a connection string or URL that can hold credentials (a password, a key or a
    token) declares this capability; once the driver is loaded, the database name of its datasources is always masked
    in the masked forms of a datasource that show a database name (\c show_db in %Qore code), such as the safe URL and
    the information of a \c db:// connection, whatever its characters.  The capability of a driver that is not loaded
    is not known: the database name of such a driver is masked only by the character rule of these forms, which masks
    a database name with \c "=", \c ";", \c "://" or a separator of a datasource string.

    A driver that can be built with an older %Qore library declares it only if
    @ref QORE_HAVE_DBI_SENSITIVE_DBNAME is defined, for example:
    @code
static constexpr int my_caps = DBI_CAP_TRANSACTION_MANAGEMENT
#ifdef QORE_HAVE_DBI_SENSITIVE_DBNAME
    | DBI_CAP_SENSITIVE_DBNAME
#endif
    ;
    @endcode

    @since %Qore 3.0 (qore#7275)
*/
#define DBI_CAP_SENSITIVE_DBNAME         (1 << 23)

//! defined when DBI drivers can declare a database name that can hold credentials with @ref DBI_CAP_SENSITIVE_DBNAME
/** %Qore code tests the parse define of the same name.

    @since %Qore 3.0 (qore#7275)
*/
#define QORE_HAVE_DBI_SENSITIVE_DBNAME 1

//! declares that the driver declares the options that choose the connection target with @ref QDBI_OPT_DESTINATION
/** The open-time sandbox checks of a datasource judge the code that chose its connection: its creators, the setters of
    its connection values and the setters of the options that choose the connection target (qore#8343).  A driver that
    declares this capability marks every such option of its own with @ref QDBI_OPT_DESTINATION (an option that names a
    data source, a connection string, a URL, a server, a TNS alias or a file), and the setters of its other options are
    not counted.  For a driver that does not declare it (a driver built for an older %Qore library, or one not updated
    yet), the setter of every option counts (fail-closed).  An option that the driver does not register would count
    as well; the library refuses to set such an option (\c DBI-OPTION-ERROR), so this is only a defensive
    backstop.

    A driver that can be built with an older %Qore library declares it only if @ref QORE_HAVE_DBI_DESTINATION_OPTIONS
    is defined, for example:
    @code
static constexpr int my_caps = DBI_CAP_TRANSACTION_MANAGEMENT
#ifdef QORE_HAVE_DBI_DESTINATION_OPTIONS
    | DBI_CAP_DESTINATION_OPTIONS
#endif
    ;
    @endcode

    @since %Qore 3.0 (qore#8343)
*/
#define DBI_CAP_DESTINATION_OPTIONS      (1 << 24)

//! The server commits each statement executed outside an explicit transaction
/** A driver declaring this capability guarantees that an SQLStatement executed in autocommit mode
    leaves no pending transaction. Registering a begin method alone provides no such guarantee.
    The statement still owns the connection until it is released.

    @since %Qore 3.0 (qore#9797)
*/
#define DBI_CAP_SERVER_AUTOCOMMIT        (1 << 25)

//! DBI option flag: the value of the option is sensitive
/** Given in qore_dbi_method_list::registerOption(const char*, const char*, const QoreTypeInfo*, int) for an option
    whose value can hold a credential (a password, a key, a passphrase or a token) or a connection string or URL that
    can embed one.  The \c "sensitive" key of the option information (DBIDriver::getOptionHash()) gives the flag to
    %Qore code, and the value of a sensitive option is masked where %Qore shows the options of a datasource.  An
    option that a driver does not declare (which the library refuses to set: a defensive backstop), and an
    option registered with qore_dbi_method_list::registerOption(const char*, const char*, const QoreTypeInfo*) without
    option flags, which makes no decision about its sensitivity, are treated as sensitive there.  Registering an option
    with option flags and without this flag is how a driver lets the value of the option be shown; the value of an
    option whose name can name a credential or a connection string or URL (such as \c "password", \c "api-key",
    \c "access_token" or \c "conn", but not \c "connect-timeout" or \c "keyspace"; the option name rule of the
    masked forms of a datasource in the %Qore language reference) is masked whatever the flags.

    @since %Qore 3.0 (qore#7070)
*/
#define QDBI_OPT_SENSITIVE (1 << 0)

//! defined when DBI drivers can declare sensitive options with @ref QDBI_OPT_SENSITIVE
/** A driver that can be built with an older %Qore library declares its sensitive options only if this macro is
    defined, for example:
    @code
#ifdef QORE_HAVE_DBI_SENSITIVE_OPTIONS
    methods.registerOption("conn", "the connection string", stringTypeInfo, QDBI_OPT_SENSITIVE);
    // not sensitive: its value can be shown
    methods.registerOption("timezone", "the server time zone", stringTypeInfo, 0);
#else
    methods.registerOption("conn", "the connection string", stringTypeInfo);
    methods.registerOption("timezone", "the server time zone", stringTypeInfo);
#endif
    @endcode

    %Qore code tests the parse define of the same name.

    @since %Qore 3.0 (qore#7070)
*/
#define QORE_HAVE_DBI_SENSITIVE_OPTIONS 1

//! DBI option flag: the option chooses the connection target
/** Given in qore_dbi_method_list::registerOption(const char*, const char*, const QoreTypeInfo*, int) by a driver that
    declares @ref DBI_CAP_DESTINATION_OPTIONS for an option whose value chooses the target of a connection, or part of
    it: a data source name, a connection string, a URL, a server, a TNS alias or a file (ex: the \c "conn" option of
    the odbc driver, the \c "url" option of the jdbc driver).  The setter of such an option counts as code that chose
    the connection in the open-time sandbox checks of a datasource (the network and filesystem policies of the code
    that chose the connection apply to its destinations), as the setters of the connection values do (qore#8343).

    @since %Qore 3.0 (qore#8343)
*/
#define QDBI_OPT_DESTINATION (1 << 1)

//! defined when DBI drivers can declare the options that choose the connection target (@ref QDBI_OPT_DESTINATION and
//! @ref DBI_CAP_DESTINATION_OPTIONS)
/** %Qore code tests the parse define of the same name.

    @since %Qore 3.0 (qore#8343)
*/
#define QORE_HAVE_DBI_DESTINATION_OPTIONS 1

#define BN_PLACEHOLDER  0
#define BN_VALUE        1

#define DBI_DEFAULT_STR_LEN 512

// DBI method codes
#define QDBI_METHOD_OPEN                      1
#define QDBI_METHOD_CLOSE                     2
#define QDBI_METHOD_SELECT                    3
#define QDBI_METHOD_SELECT_ROWS               4
#define QDBI_METHOD_EXEC                      5
#define QDBI_METHOD_COMMIT                    6
#define QDBI_METHOD_ROLLBACK                  7
#define QDBI_METHOD_BEGIN_TRANSACTION         8
#define QDBI_METHOD_GET_SERVER_VERSION        9
#define QDBI_METHOD_GET_CLIENT_VERSION       10
#define QDBI_METHOD_EXECRAW                  11
#define QDBI_METHOD_STMT_PREPARE             12
#define QDBI_METHOD_STMT_PREPARE_RAW         13
#define QDBI_METHOD_STMT_BIND                14
#define QDBI_METHOD_STMT_BIND_PLACEHOLDERS   15
#define QDBI_METHOD_STMT_BIND_VALUES         16
#define QDBI_METHOD_STMT_EXEC                17
#define QDBI_METHOD_STMT_FETCH_ROW           18
#define QDBI_METHOD_STMT_FETCH_ROWS          19
#define QDBI_METHOD_STMT_FETCH_COLUMNS       20
#define QDBI_METHOD_STMT_NEXT                21
#define QDBI_METHOD_STMT_CLOSE               22
#define QDBI_METHOD_STMT_AFFECTED_ROWS       23
#define QDBI_METHOD_STMT_GET_OUTPUT          24
#define QDBI_METHOD_STMT_GET_OUTPUT_ROWS     25
#define QDBI_METHOD_STMT_DEFINE              26
#define QDBI_METHOD_SELECT_ROW               27
#define QDBI_METHOD_OPT_SET                  28
#define QDBI_METHOD_OPT_GET                  29
#define QDBI_METHOD_STMT_DESCRIBE            30
#define QDBI_METHOD_DESCRIBE                 31
#define QDBI_METHOD_STMT_FREE                32
#define QDBI_METHOD_STMT_EXEC_DESCRIBE       33
#define QDBI_METHOD_GET_DRIVER_REAL_NAME     34
#define QDBI_METHOD_SELECT_TYPED             35
#define QDBI_METHOD_SELECT_ROWS_TYPED        36
#define QDBI_METHOD_SELECT_COLUMNAR          37
#define QDBI_METHOD_STMT_FETCH_COLUMNAR      38
#define QDBI_METHOD_BULK_LOAD_BEGIN          39
#define QDBI_METHOD_BULK_LOAD_ROWS           40
#define QDBI_METHOD_BULK_LOAD_END            41
//! the close method that can report an error closing the connection; see q_dbi_close_sink_t
/** @since %Qore 3.0
*/
#define QDBI_METHOD_CLOSE_SINK               42
//! the method that gives the destinations of a connection, which are checked against the sandbox; see q_dbi_get_connect_targets_t
/** @since %Qore 3.0
*/
#define QDBI_METHOD_GET_CONNECT_TARGETS      43

#define QDBI_VALID_CODES 43

/* DBI EVENT Types
   all DBI events must have the following keys:
   - user: db username (if available)
   - db: db name (if available)
   - eventtype: integer event code
*/
//! the DBI warning event code
/** warning events have the following additional keys: \c warning (the warning or error code), \c desc (its
    description), and optionally \c info (more information); events also have an \c arg key with the argument given
    when the event queue was set, if any
*/
#define QDBI_EVENT_WARNING      1

class Datasource;
class ExceptionSink;
class QoreString;
class QoreListNode;
class QoreHashNode;
class QoreNamespace;
class SQLStatement;
class QoreColumnarResult;

// DBI method signatures - note that only get_client_version uses a "const Datasource"
// the others do not so that automatic reconnects can be supported (which will normally
// require writing to the Datasource)

//! signature for the DBI "open" method - must be defined in each DBI driver
/** @param ds the Datasource for the connection
    @param xsink if any errors occur, error information should be added to this object
    @return 0 for OK, non-zero for error
*/
typedef int (*q_dbi_open_t)(Datasource* ds, ExceptionSink* xsink);

//! signature for the DBI "close" method - must be defined in each DBI driver
/** this function cannot raise an exception and its return value is ignored; a driver that can fail to close a
    connection should also register a q_dbi_close_sink_t method with @ref QDBI_METHOD_CLOSE_SINK, which is called
    instead of this one when it is registered

    @param ds the Datasource for the connection to close
    @return 0 for OK, non-zero for error
*/
typedef int (*q_dbi_close_t)(Datasource* ds);

//! signature for the DBI "close" method that can report an error closing the connection
/** Registered with @ref QDBI_METHOD_CLOSE_SINK; when it is registered, the Qore library calls it instead of the
    q_dbi_close_t method to close every connection of the driver.  A driver that also supports earlier versions of
    Qore registers both methods, as earlier versions call only the q_dbi_close_t method.

    The method must close the connection and release the driver's connection data, clearing it with
    Datasource::setPrivateData() with the argument nullptr, in every case, also when it reports an error: the
    Datasource is closed after the call whatever its result.  If the connection cannot be closed cleanly, an
    exception describing the error should be added to \a xsink and -1 returned.

    The error is raised where the close was requested: by Datasource::close(ExceptionSink*), Datasource::reset(), and
    the %Qore-level close, reset and destruction of a Datasource or DatasourcePool object.  A close that cleans up
    after an error that is already being reported, after the connection was lost (Datasource::connectionAborted())
    or after a connection option failed while the connection was opened, and a close with no caller that can
    receive an error (Datasource::close() and the Datasource destructor), report the error as a DBI warning event
    (@ref QDBI_EVENT_WARNING) on the datasource's event queue instead; the error is discarded if no event queue is
    set.

    @param ds the Datasource for the connection to close
    @param xsink if the connection cannot be closed cleanly, error information should be added to this object

    @return 0 for OK, -1 if an exception was added to \a xsink

    @since %Qore 3.0
*/
typedef int (*q_dbi_close_sink_t)(Datasource* ds, ExceptionSink* xsink);

//! signature for the DBI "select" method - must be defined in each DBI driver
/**
    @param ds the Datasource for the connection
    @param str the SQL string to execute, may not be in the encoding of the Datasource
    @param args arguments for placeholders or DBI formatting codes in the SQL string
    @param xsink if any errors occur, error information should be added to this object
    @return the data returned by executing the SQL or 0
*/
typedef QoreValue (*q_dbi_select_t)(Datasource* ds, const QoreString* str, const QoreListNode* args, ExceptionSink* xsink);

//! signature for the DBI "selectRows" method - must be defined in each DBI driver
/**
    @param ds the Datasource for the connection
    @param str the SQL string to execute, may not be in the encoding of the Datasource
    @param args arguments for placeholders or DBI formatting codes in the SQL string
    @param xsink if any errors occur, error information should be added to this object
    @return the data returned by executing the SQL or 0
*/
typedef QoreValue (*q_dbi_select_rows_t)(Datasource* ds, const QoreString* str, const QoreListNode* args, ExceptionSink* xsink);

//! signature for the optional DBI "selectTyped" method
/**
    @param ds the Datasource for the connection
    @param str the SQL string to execute, may not be in the encoding of the Datasource
    @param args arguments for placeholders or DBI formatting codes in the SQL string
    @param xsink if any errors occur, error information should be added to this object
    @return a typed column-oriented result hash or another driver-specific value

    @since %Qore 3.0
*/
typedef QoreValue (*q_dbi_select_typed_t)(Datasource* ds, const QoreString* str, const QoreListNode* args,
    ExceptionSink* xsink);

//! signature for the optional DBI "selectRowsTyped" method
/**
    @param ds the Datasource for the connection
    @param str the SQL string to execute, may not be in the encoding of the Datasource
    @param args arguments for placeholders or DBI formatting codes in the SQL string
    @param xsink if any errors occur, error information should be added to this object
    @return a typed row-oriented result list or another driver-specific value

    @since %Qore 3.0
*/
typedef QoreValue (*q_dbi_select_rows_typed_t)(Datasource* ds, const QoreString* str, const QoreListNode* args,
    ExceptionSink* xsink);

//! signature for the optional DBI "selectColumnar" method
/**
    @param ds the Datasource for the connection
    @param str the SQL string to execute, may not be in the encoding of the Datasource
    @param args arguments for placeholders or DBI formatting codes in the SQL string
    @param xsink if any errors occur, error information should be added to this object
    @return a columnar result; caller owns the reference

    @since %Qore 3.0
*/
typedef QoreColumnarResult* (*q_dbi_select_columnar_t)(Datasource* ds, const QoreString* str,
    const QoreListNode* args, ExceptionSink* xsink);

//! signature for the DBI "selectRow" method - must be defined in each DBI driver
/** if the SQL causes more than 1 row to be returned, then the driver must raise an exception
    @param ds the Datasource for the connection
    @param str the SQL string to execute, may not be in the encoding of the Datasource; must cause at most one row to be returned
    @param args arguments for placeholders or DBI formatting codes in the SQL string
    @param xsink if any errors occur, error information should be added to this object
    @return the row data returned by executing the SQL or 0
    @since qore 0.8.2
*/
typedef QoreHashNode* (*q_dbi_select_row_t)(Datasource* ds, const QoreString* str, const QoreListNode* args, ExceptionSink* xsink);

//! signature for the DBI "execSQL" method - must be defined in each DBI driver
/**
    @param ds the Datasource for the connection
    @param str the SQL string to execute, may not be in the encoding of the Datasource
    @param args arguments for placeholders or DBI formatting codes in the SQL string
    @param xsink if any errors occur, error information should be added to this object
    @return the data returned by executing the SQL or 0
*/
typedef QoreValue (*q_dbi_exec_t)(Datasource* ds, const QoreString* str, const QoreListNode* args, ExceptionSink* xsink);

//! signature for the DBI "execRawSQL" method - must be defined in each DBI driver
/**
   @param ds the Datasource for the connection
   @param str the SQL string to execute, may not be in the encoding of the Datasource
   @param xsink if any errors occur, error information should be added to this object
   @return the data returned by executing the SQL or 0
*/
typedef QoreValue (*q_dbi_execraw_t)(Datasource* ds, const QoreString* str, ExceptionSink* xsink);

//! signature for the DBI "commit" method - must be defined in each DBI driver
/**
    @param ds the Datasource for the connection
    @param xsink if any errors occur, error information should be added to this object
    @return 0 for OK, non-zero for error
*/
typedef int (*q_dbi_commit_t)(Datasource* ds, ExceptionSink* xsink);

//! signature for the DBI "rollback" method - must be defined in each DBI driver
/**
    @param ds the Datasource for the connection
    @param xsink if any errors occur, error information should be added to this object
    @return 0 for OK, non-zero for error
*/
typedef int (*q_dbi_rollback_t)(Datasource* ds, ExceptionSink* xsink);

//! signature for the DBI "begin_transaction" method, should only be defined for drivers needing this to explicitly start a transaction
/**
    @param ds the Datasource for the connection
    @param xsink if any errors occur, error information should be added to this object
    @return 0 for OK, non-zero for error
*/
typedef int (*q_dbi_begin_transaction_t)(Datasource* ds, ExceptionSink* xsink);

//! signature for the "get_server_version" method
/**
    @param ds the Datasource for the connection
    @param xsink if any errors occur, error information should be added to this object
    @return a value describing the server's version
*/
typedef QoreValue (*q_dbi_get_server_version_t)(Datasource* ds, ExceptionSink* xsink);

//! signature for the "get_client_version" method
/**
    @param ds the Datasource for the connection
    @param xsink if any errors occur, error information should be added to this object
    @return a value describing the client's version
*/
typedef QoreValue (*q_dbi_get_client_version_t)(const Datasource* ds, ExceptionSink* xsink);

//! signature for the "get_driver_real_name" method
/**
    @param ds the Datasource for the connection
    @param xsink if any errors occur, error information should be added to this object
    @return a value describing the database name
*/
typedef QoreStringNode* (*q_dbi_get_driver_real_name_t)(Datasource* ds, ExceptionSink* xsink);

//! prepare statement and process placeholder specifications and bind parameters
/** @returns -1 = an exception occurred, 0 = OK
 */
typedef int (*q_dbi_stmt_prepare_t)(SQLStatement* stmt, const QoreString& str, const QoreListNode* args, ExceptionSink* xsink);

//! prepare statement with no bind parsing
/** @returns -1 = an exception occurred, 0 = OK
 */
typedef int (*q_dbi_stmt_prepare_raw_t)(SQLStatement* stmt, const QoreString& str, ExceptionSink* xsink);

//! bind input values and optionally describe output parameters
/** @returns -1 = an exception occurred, 0 = OK
 */
typedef int (*q_dbi_stmt_bind_t)(SQLStatement* stmt, const QoreListNode& l, ExceptionSink* xsink);

//! execute statement
/** @returns -1 = an exception occurred, 0 = OK
 */
typedef int (*q_dbi_stmt_exec_t)(SQLStatement* stmt, ExceptionSink* xsink);

//! get number of affected rows
/** @returns number of rows affected by last query
 */
typedef int (*q_dbi_stmt_affected_rows_t)(SQLStatement* stmt, ExceptionSink* xsink);

//! get output values, any row sets are returned as a hash of lists
/** @returns a hash of output values, any row sets are returned as a hash of lists
 */
typedef QoreHashNode* (*q_dbi_stmt_get_output_t)(SQLStatement* stmt, ExceptionSink* xsink);

//! get output values, any row sets are returned as a list of hashes
/** @returns a hash of output values, any row sets are returned as a list of hashes
 */
typedef QoreHashNode* (*q_dbi_stmt_get_output_rows_t)(SQLStatement* stmt, ExceptionSink* xsink);

typedef int (*q_dbi_stmt_define_t)(SQLStatement* stmt, ExceptionSink* xsink);
typedef QoreHashNode* (*q_dbi_stmt_fetch_row_t)(SQLStatement* stmt, ExceptionSink* xsink);
typedef QoreHashNode* (*q_dbi_stmt_fetch_columns_t)(SQLStatement* stmt, int rows, ExceptionSink* xsink);
typedef QoreListNode* (*q_dbi_stmt_fetch_rows_t)(SQLStatement* stmt, int rows, ExceptionSink* xsink);
typedef QoreColumnarResult* (*q_dbi_stmt_fetch_columnar_t)(SQLStatement* stmt, int rows, ExceptionSink* xsink);
typedef bool (*q_dbi_stmt_next_t)(SQLStatement* stmt, ExceptionSink* xsink);
typedef int (*q_dbi_stmt_close_t)(SQLStatement* stmt, ExceptionSink* xsink);

typedef int (*q_dbi_option_set_t)(Datasource* ds, const char* opt, const QoreValue val, ExceptionSink* xsink);
typedef QoreValue (*q_dbi_option_get_t)(const Datasource* ds, const char* opt);

//! signature for starting a native bulk-load operation
/** The driver must validate dynamic availability before starting the native operation.  Returning 1
    allows a caller using an automatic policy to fall back to ordinary inserts; returning -1 is a
    hard error and requires an exception in \a xsink.

    The table and column names are already rendered for use in SQL by SqlUtil.  Driver-specific
    behavior can be selected with \a options.

    @param ds the Datasource for the connection
    @param table the SQL-rendered target table name
    @param columns SQL-rendered target column names in the same order as the rows hash
    @param options optional driver-specific bulk-load options
    @param xsink if any errors occur, error information should be added to this object
    @return 0 if the native operation was started, 1 if it is dynamically unavailable, -1 on error
    @throw driver-specific exception for invalid input or a hard native-mechanism failure

    @since %Qore 3.0
*/
typedef int (*q_dbi_bulk_load_begin_t)(Datasource* ds, const QoreString* table, const QoreListNode* columns,
    const QoreHashNode* options, ExceptionSink* xsink);

//! signature for sending one block of rows to a native bulk-load operation
/** @param ds the Datasource for the connection
    @param rows a hash of column lists or scalar constants; hash order matches the columns passed to begin
    @param xsink if any errors occur, error information should be added to this object
    @return 0 for OK, -1 on error
    @throw driver-specific exception for invalid input or native row-delivery failure

    @since %Qore 3.0
*/
typedef int (*q_dbi_bulk_load_rows_t)(Datasource* ds, const QoreHashNode* rows, ExceptionSink* xsink);

//! signature for ending a native bulk-load operation
/** Drivers own mutation-observer stream reporting for native bulk loads and must report exactly one
    end boundary for every begin boundary they successfully reported.

    @param ds the Datasource for the connection
    @param success true to finish the load normally, false to abort it
    @param xsink if any errors occur, error information should be added to this object
    @return 0 for OK, -1 on error
    @throw driver-specific exception for native finalization or abort failure

    @since %Qore 3.0
*/
typedef int (*q_dbi_bulk_load_end_t)(Datasource* ds, bool success, ExceptionSink* xsink);

//! returns the destinations that a connection of the datasource would reach, for the sandbox
/** Registered with @ref QDBI_METHOD_GET_CONNECT_TARGETS.  The Qore library calls it before it opens a connection
    whose connection values were chosen by code that a sandbox restricting network or filesystem access governs (see
    Datasource::getConnectChoosers()), and checks every destination against the policy of each such sandbox before the
    driver connects; see Datasource::getCheckedConnectTargets().  It is not called for other connections, and a driver
    that does not register it (and does not declare @ref DBI_CAP_LOCAL_ONLY) cannot be used for such connections: the
    Qore library raises \c NETWORK-ACCESS-DENIED for them.

    The destinations are determined exactly as the client library of the driver would determine them, including the
    defaults that it reads from the environment and its configuration; a connection whose destinations cannot be
    determined (a destination chosen by a service or configuration file, or by the server during the connection, for
    example) must be refused by the function with \c NETWORK-ACCESS-DENIED.

    @param ds the datasource, with the connection values that the connection is opened with
    @param xsink if an error occurs, the error must be added to this object

    @return a list of hashes, one for each destination in the order in which the driver tries them: either a hash
    with a \c "socket" key (a string: the path of a UNIX socket), or a hash with a \c "host" key (a string: a host
    name or a numeric address) and a \c "port" key (an int: the TCP port); the caller owns the reference; nullptr
    if an exception was raised

    @since %Qore 3.0
*/
typedef QoreListNode* (*q_dbi_get_connect_targets_t)(Datasource* ds, ExceptionSink* xsink);

//! signature for the DBI "describe" method
/**
    @param ds the Datasource for the connection
    @param str the SQL string to execute, may not be in the encoding of the Datasource, must return a result set to be described
    @param args arguments for placeholders or DBI formatting codes in the SQL string
    @param xsink if any errors occur, error information should be added to this object
    @return the data returned by executing the SQL or 0
*/
typedef QoreHashNode* (*q_dbi_describe_t)(Datasource* ds, const QoreString* str, const QoreListNode* args, ExceptionSink* xsink);

//! Creates a typed column-oriented DBI result from a hash of column lists and optional describe metadata.
/** @param ds the Datasource owning the result shape cache
    @param columns a hash where keys are column names and values are column lists
    @param desc optional describe metadata in SQLStatement::describe() format
    @param xsink if any errors occur, error information should be added to this object
    @return a typed hashdecl-backed column result; caller owns the reference

    @since %Qore 3.0
*/
DLLEXPORT QoreHashNode* qore_dbi_make_typed_select_result(Datasource* ds, const QoreHashNode* columns,
    const QoreHashNode* desc, ExceptionSink* xsink);

//! Creates a typed row-oriented DBI result from a list of row hashes and optional describe metadata.
/** @param ds the Datasource owning the result shape cache
    @param rows a list where each value is a row hash
    @param desc optional describe metadata in SQLStatement::describe() format
    @param xsink if any errors occur, error information should be added to this object
    @return a list of typed hashdecl-backed rows; caller owns the reference

    @since %Qore 3.0
*/
DLLEXPORT QoreListNode* qore_dbi_make_typed_select_rows_result(Datasource* ds, const QoreListNode* rows,
    const QoreHashNode* desc, ExceptionSink* xsink);

//! defined if qore_dbi_check_connect_path() and qore_dbi_connect_restricted() are available
/** @since %Qore 3.0
*/
#define QORE_HAS_DBI_CHECK_CONNECT_PATH 1

//! checks a local path that a connection of the datasource opens against the sandbox of the code that chose it
/** For a driver whose connections open local files (see @ref DBI_CAP_LOCAL_ONLY): the path is checked against the
    filesystem policy of every sandbox that governed the code that chose the connection values of the datasource (its
    creators and the setters of the values that the connection uses; see Datasource::getConnectChoosers()), not
    against the policy of the code that opens the connection

    @param ds the datasource whose connection is being opened
    @param path the path that the connection opens
    @param mode the access mode (\c QSEC_READ, \c QSEC_WRITE, \c QSEC_CREATE, ...)
    @param xsink a denial is raised here (\c FILESYSTEM-ACCESS-DENIED)

    @return 0 if every policy allows the access, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_dbi_check_connect_path(Datasource* ds, const char* path, int mode, ExceptionSink* xsink);

//! defined if qore_dbi_pin_connect_path() and the qore_dbi_pinned_path_*() functions are available
/** @since %Qore 3.0
*/
#define QORE_HAS_DBI_PIN_CONNECT_PATH 1

//! a local path of a connection pinned with qore_dbi_pin_connect_path(); opaque
struct QoreDbiPinnedPath;

//! checks a local path that a connection of the datasource opens as qore_dbi_check_connect_path() does, and pins it
/** The path is checked against the filesystem policy of every sandbox that governed the code that chose the
    connection values of the datasource, and the directory that holds the file is pinned against a concurrent change
    of the filesystem: the driver opens the file, and the files that belong to it (such as the journal of a database
    file), with qore_dbi_pinned_path_open(), relative to the directory checked and without following a link, and keeps
    the pinned path for as long as the connection opens files with it (freeing it while the connection uses files in
    the directory releases the directory).  Without a sandbox that restricts the connection, the files are opened by
    their names.

    The files that belong to the file (its name followed by a suffix, see qore_dbi_pinned_path_open()) are covered by
    the check of the file: a rule of the policy for the name of such a file is not consulted.  With \c QSEC_CREATE,
    the directory that holds the file is pinned and the file is not reached through a link (an existing file that is
    a link is not opened); otherwise the file that the path reaches is pinned.

    @param ds the datasource whose connection is being opened
    @param path the path of the file that the connection opens
    @param mode the access mode (\c QSEC_READ, \c QSEC_WRITE, \c QSEC_CREATE, ...); with \c QSEC_CREATE the file can
    be created
    @param xsink a denial is raised here (\c FILESYSTEM-ACCESS-DENIED), or the error of a path that cannot be pinned

    @return the pinned path, which the caller frees with qore_dbi_pinned_path_free(), or nullptr if an exception was
    raised

    @note on Windows the path is checked but not pinned

    @since %Qore 3.0
*/
DLLEXPORT QoreDbiPinnedPath* qore_dbi_pin_connect_path(Datasource* ds, const char* path, int mode,
        ExceptionSink* xsink);

//! opens the file of a pinned path, or a file that belongs to it, relative to the directory checked
/** The file is opened without following a link (a file that was replaced by a link after the check is not opened)

    @param pin the pinned path
    @param suffix appended to the name of the file to open a file that belongs to it in the same directory (for
    example \c "-journal"), or nullptr for the file itself
    @param flags the flags of open(2); \c O_NOFOLLOW and \c O_CLOEXEC are added; the access that they give must be
    one that the path was checked for (write access, \c O_TRUNC and \c O_CREAT need \c QSEC_WRITE, and \c O_CREAT
    also \c QSEC_CREATE), otherwise the open fails with \c EACCES
    @param mode the mode of a file created

    @return the descriptor, or -1 for an error (errno is set; \c EINVAL for a suffix that contains a \c '/')

    @since %Qore 3.0
*/
DLLEXPORT int qore_dbi_pinned_path_open(const QoreDbiPinnedPath* pin, const char* suffix, int flags, int mode);

//! removes a file that belongs to the file of a pinned path (or the file itself), relative to the directory checked
/** @param pin the pinned path, which must have been checked for \c QSEC_DELETE or \c QSEC_WRITE
    @param suffix appended to the name of the file (see qore_dbi_pinned_path_open()), or nullptr for the file itself

    @return 0 for OK, -1 for an error (errno is set)

    @since %Qore 3.0
*/
DLLEXPORT int qore_dbi_pinned_path_unlink(const QoreDbiPinnedPath* pin, const char* suffix);

//! checks the access of a file that belongs to the file of a pinned path (or the file itself), without following a link
/** @param pin the pinned path
    @param suffix appended to the name of the file (see qore_dbi_pinned_path_open()), or nullptr for the file itself
    @param amode the access (\c F_OK, \c R_OK, \c W_OK, as for access(2))

    @return 0 for access, -1 otherwise (errno is set)

    @since %Qore 3.0
*/
DLLEXPORT int qore_dbi_pinned_path_access(const QoreDbiPinnedPath* pin, const char* suffix, int amode);

//! returns the descriptor of the directory that holds the file of a pinned path, or \c AT_FDCWD if it is not pinned
/** For a driver that opens the files itself (for example through the VFS of its client library): it opens the name
    that qore_dbi_pinned_path_leaf() returns relative to the descriptor with \c openat() and \c O_NOFOLLOW; the
    descriptor belongs to the pinned path.  On Linux it is an \c O_PATH descriptor: to synchronize the directory, open
    \c "." relative to it

    @since %Qore 3.0
*/
DLLEXPORT int qore_dbi_pinned_path_dirfd(const QoreDbiPinnedPath* pin);

//! returns the name of the file of a pinned path in the directory that qore_dbi_pinned_path_dirfd() returns
/** @since %Qore 3.0
*/
DLLEXPORT const char* qore_dbi_pinned_path_leaf(const QoreDbiPinnedPath* pin);

//! returns a path of the file of a pinned path for a client library that can only open a file by its name
/** On Linux, a path through the procfs link of the directory held, which reaches the directory checked; the client
    library must open it as it is (not canonicalize it, which reaches the name again), and a file replaced by a link
    after the check is followed: prefer qore_dbi_pinned_path_open(); on other systems the canonical path checked.
    Without a sandbox that restricts the connection, the path as given

    @since %Qore 3.0
*/
DLLEXPORT const char* qore_dbi_pinned_path_get(const QoreDbiPinnedPath* pin);

//! frees a path pinned with qore_dbi_pin_connect_path(); nullptr is accepted
/** @since %Qore 3.0
*/
DLLEXPORT void qore_dbi_pinned_path_free(QoreDbiPinnedPath* pin);

//! defined if qore_dbi_check_connect_address() is available
/** @since %Qore 3.0
*/
#define QORE_HAS_DBI_CHECK_CONNECT_ADDRESS 1

#ifndef _WIN32
//! checks an address that a connection of the datasource reached against the sandbox of the code that chose it
/** For a driver whose client library can connect to an address that it did not report as a destination of the
    connection (see @ref QDBI_METHOD_GET_CONNECT_TARGETS), for example by following a redirect of the server while it
    connects: the driver checks the address that the connection reached before it sends anything else, such as the
    credentials.  The address is checked against the network policy of every sandbox that governed the code that chose
    the connection values of the datasource, exactly as the destinations are checked before the connection: with the
    same record of that code, taken with the connection values in use (see Datasource::getConnectChoosers()), so that
    a driver's check cannot differ from the Qore library's.

    @param ds the datasource whose connection is being opened
    @param hostname the host name that the address was resolved from, so that a host name pattern of the policy
    applies, or nullptr for an address that has no host name (an address that the server redirected to, for example)
    @param addr the address that the connection reached
    @param len the length of \a addr
    @param xsink a denial is raised here (\c NETWORK-ACCESS-DENIED)

    @return 0 if every policy allows the address (also when no sandbox restricts the connection), -1 if an exception
    was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_dbi_check_connect_address(Datasource* ds, const char* hostname, const struct sockaddr* addr,
        socklen_t len, ExceptionSink* xsink);
#endif

//! returns true if a sandbox that restricts network or filesystem access governed the code that chose the connection values of the datasource
/** A driver that cannot check a resource of a connection (such as a URI that names options and files) refuses it if
    this function returns true

    @param ds the datasource whose connection is being opened

    @return true if a sandbox that restricts network or filesystem access governed a creator of the datasource or the
    setter of a connection value that the connection uses; true also if the record of these cannot be read

    @since %Qore 3.0
*/
DLLEXPORT bool qore_dbi_connect_restricted(Datasource* ds);

//! defined if qore_dbi_check_reconnect() is available
/** @since %Qore 3.0
*/
#define QORE_HAS_DBI_CHECK_RECONNECT 1

//! checks a reconnect of an open connection that the driver makes itself, as Datasource::open() checks a connection
/** A driver calls it before it connects again without Datasource::open() (a reset of the connection of its client
    library after the server closed it, for example), while its thread holds the connection.  The reconnect is decided
    with the policies in force now, as an open of the connection would be decided:
    - the code that chose the connection target must still be allowed to choose one (the raw datasource policy of its
      sandbox, see @ref sandbox_raw_datasources), or \c DATASOURCE-ACCESS-DENIED is raised
    - every destination that was checked when the connection was opened (Datasource::getCheckedConnectTargets()) is
      checked again against the network and filesystem policy of every sandbox that governed the code that chose the
      connection, without resolving a host name again: the driver reconnects to the checked addresses only; a denial
      raises \c NETWORK-ACCESS-DENIED or \c FILESYSTEM-ACCESS-DENIED
    - a connection that was opened while no such sandbox restricted it, which a sandbox restricts now, cannot
      reconnect (\c NETWORK-ACCESS-DENIED): its destinations were never checked; it must be reopened

    A connection that no sandbox restricts now, and a connection of a driver that declares @ref DBI_CAP_LOCAL_ONLY
    (which checks its local resources itself), may reconnect.  When the record of the code that chose the connection
    cannot be read, the reconnect is refused.

    When the function refuses the reconnect, the driver does not connect, raises the exception for the operation that
    needed the reconnect, and calls Datasource::connectionAborted(), so that the next use of the datasource reopens it
    with Datasource::open(), which checks the connection again.

    The sink may already hold an exception of the operation that needs the reconnect (for example the loss of the
    transaction that the driver reports before it reconnects): the decision does not depend on it, and a denial is
    added after it.

    @param ds the datasource whose connection the driver reconnects
    @param xsink a denial is raised here; it may already hold an exception, which does not affect the decision

    @return 0 if the driver may reconnect, -1 if it may not (a denial was added to \a xsink)

    @since %Qore 3.0
*/
DLLEXPORT int qore_dbi_check_reconnect(Datasource* ds, ExceptionSink* xsink);

//! defined if qore_dbi_msg_restricted() and qore_dbi_raise_connect_denied() are available
/** @since %Qore 3.0
*/
#define QORE_HAS_DBI_CONNECT_DENIED_MSG 1

//! returns true if database connection error messages for the current call must name no value of the connection
/** Returns true when messages are restricted, the calling code is restricted from external information, or the
    calling code is sandboxed or acts for sandboxed code (the same rule as filesystem policy messages, following
    the code receiving the error rather than the creator of the Datasource object).
    Trusted, unrestricted host code (including code of a trusted, non-restricted sandbox) receives full diagnostic
    detail even when working with a datasource whose connection values were chosen by sandboxed code.

    @note An exception that trusted code catches, retains, and later passes to sandboxed code keeps the full text
    that was built when it was raised; trusted code must not forward such exceptions to untrusted callers verbatim.

    @since %Qore 3.0
*/
DLLEXPORT bool qore_dbi_msg_restricted();

//! raises a database connection denial exception with a restricted or full description depending on the caller
/** When qore_dbi_msg_restricted() is true, raises \a err with \a restricted_desc (which names no value of the
    connection: no host name, address, port, socket path, or configuration file path); otherwise raises
    \a err with \a full_desc.  The chosen text is sanitized for \c QCS_DEFAULT.

    @param xsink exception sink
    @param err the exception error code (for example \c "NETWORK-ACCESS-DENIED" or \c "FILESYSTEM-ACCESS-DENIED")
    @param restricted_desc neutral description for sandboxed or restricted callers (names no value of the connection)
    @param full_desc full diagnostic description for trusted callers

    @since %Qore 3.0
*/
DLLEXPORT void qore_dbi_raise_connect_denied(ExceptionSink* xsink, const char* err,
        const char* restricted_desc, const char* full_desc);

//! numeric/decimal/number values converted to optimal Qore type (either int or number)
#define DBI_OPT_NUMBER_OPT "optimal-numbers"
//! numeric/decimal/number values converted to Qore strings (original solution)
#define DBI_OPT_NUMBER_STRING "string-numbers"
//! numeric/decimal/number values converted to arbitrary-precision number values
#define DBI_OPT_NUMBER_NUMERIC "numeric-numbers"
//! set server=side timezone rules for automatic conversions/date-time value tagging
#define DBI_OPT_TIMEZONE "timezone"

//! this is the data structure Qore DBI drivers will use to pass the supported DBI methods
/** the minimum methods that must be supported are: open, close, select, selectRows, execSQL, execRawSQL, commit, and rollback
 */
class qore_dbi_method_list {
    friend struct qore_dbi_mlist_private;

private:
    struct qore_dbi_mlist_private* priv; // private implementation

    // not implemented
    DLLLOCAL qore_dbi_method_list(const qore_dbi_method_list&);
    DLLLOCAL qore_dbi_method_list& operator=(const qore_dbi_method_list&);

public:
    DLLEXPORT qore_dbi_method_list();
    DLLEXPORT ~qore_dbi_method_list();

    // covers open, close_sink, commit, rollback, and begin transaction (q_dbi_close_sink_t is the same type as
    // q_dbi_open_t)
    DLLEXPORT void add(int code, q_dbi_open_t method);
    // for close
    DLLEXPORT void add(int code, q_dbi_close_t method);
    // covers select, select_rows, select, and exec
    DLLEXPORT void add(int code, q_dbi_select_t method);
    // covers select_columnar
    DLLEXPORT void add(int code, q_dbi_select_columnar_t method);
    // covers select_row
    DLLEXPORT void add(int code, q_dbi_select_row_t method);
    // covers execRaw
    DLLEXPORT void add(int code, q_dbi_execraw_t method);
    // covers get_server_version
    DLLEXPORT void add(int code, q_dbi_get_server_version_t method);
    // covers get_client_version
    DLLEXPORT void add(int code, q_dbi_get_client_version_t method);
    // covers get_driver_real_name
    DLLEXPORT void add(int code, q_dbi_get_driver_real_name_t method);

    // covers prepare
    DLLEXPORT void add(int code, q_dbi_stmt_prepare_t method);
    // covers prepare_raw
    DLLEXPORT void add(int code, q_dbi_stmt_prepare_raw_t method);
    // covers bind, bind_placeholders, bind_values
    DLLEXPORT void add(int code, q_dbi_stmt_bind_t method);
    // covers exec, close, affected_rows, define, and exec_describe
    DLLEXPORT void add(int code, q_dbi_stmt_exec_t method);
    // covers fetch_row, get_output, and get_output_rows
    DLLEXPORT void add(int code, q_dbi_stmt_fetch_row_t method);
    // covers fetch_columns
    DLLEXPORT void add(int code, q_dbi_stmt_fetch_columns_t method);
    // covers fetch_columnar
    DLLEXPORT void add(int code, q_dbi_stmt_fetch_columnar_t method);
    // covers fetch_rows
    DLLEXPORT void add(int code, q_dbi_stmt_fetch_rows_t method);
    // covers next
    DLLEXPORT void add(int code, q_dbi_stmt_next_t method);

    // covers native bulk-load begin
    DLLEXPORT void add(int code, q_dbi_bulk_load_begin_t method);
    // covers native bulk-load rows
    DLLEXPORT void add(int code, q_dbi_bulk_load_rows_t method);
    // covers native bulk-load end
    DLLEXPORT void add(int code, q_dbi_bulk_load_end_t method);

    //! covers @ref QDBI_METHOD_GET_CONNECT_TARGETS
    /** @since %Qore 3.0
    */
    DLLEXPORT void add(int code, q_dbi_get_connect_targets_t method);

    // covers set option
    DLLEXPORT void add(int code, q_dbi_option_set_t method);
    // covers get option
    DLLEXPORT void add(int code, q_dbi_option_get_t method);

    //! registers a valid option without option flags
    /** This variant makes no decision about the sensitivity of the option: the value of the option is masked where
        %Qore shows the options of a datasource (as the value of an option that the driver does not declare); a driver
        registers an option whose value can be shown with
        registerOption(const char*, const char*, const QoreTypeInfo*, int) and without @ref QDBI_OPT_SENSITIVE
    */
    DLLEXPORT void registerOption(const char* name, const char* desc, const QoreTypeInfo* type = 0);

    //! registers a valid option with option flags
    /** @param name the name of the option
        @param desc the description of the option
        @param type the type of the option's value, or nullptr for any type
        @param flags the option flags: @ref QDBI_OPT_SENSITIVE for an option whose value can hold a credential (a
        password, a key or a token) or a connection string or URL that can embed one; an option registered with a flag
        that the library does not know counts as sensitive (fail-closed)

        This variant is a decision about the sensitivity of the option: an option registered with it without
        @ref QDBI_OPT_SENSITIVE is the only kind whose value %Qore shows in the masked forms of a datasource, and only
        as a string that a datasource string can show; the value of an option whose name can name a credential or a
        connection string or URL (see @ref QDBI_OPT_SENSITIVE) is masked whatever the flags.

        A driver that can be built with an older %Qore library uses this variant only if
        @ref QORE_HAVE_DBI_SENSITIVE_OPTIONS is defined.

        @since %Qore 3.0 (qore#7070)
    */
    DLLEXPORT void registerOption(const char* name, const char* desc, const QoreTypeInfo* type, int flags);
};

//! this class provides the internal link to the database driver for Qore's DBI layer
/**
     most of these functions are not exported; the Datasource class should be used
    instead of using the DBIDriver class directly
    @see Datasource
*/
class DBIDriver {
    friend struct qore_dbi_private;

private:
    //! private implementation
    struct qore_dbi_private* priv;

    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL DBIDriver(const DBIDriver&);
    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL DBIDriver& operator=(const DBIDriver&);

public:
    //! this is the only public exported function available in this class
    /**
         @return the name of the driver (ex: "oracle")
    */
    DLLEXPORT const char* getName() const;

    //! returns true if the driver supports the statement API
    DLLEXPORT bool hasStatementAPI() const;

    //! returns the valid options for this driver with descriptions
    /** @return a hash where the keys are valid option names, and the values are hashes with the following keys:
        - \c "desc": a string description of the option
        - \c "type": a string giving the data type restriction for the option
        - \c "sensitive": @ref True if the driver declares the option's value sensitive with @ref QDBI_OPT_SENSITIVE
          (since %Qore 3.0)
        - \c "showable": @ref True if the value of the option can be shown in the masked forms of a datasource: the
          option is registered with option flags, not sensitive, and its name names no credential; an option registered
          without option flags gives \c "sensitive": @ref False and \c "showable": @ref False (since %Qore 3.0)

        The caller owns the reference count for the hash returned
    */
    DLLEXPORT QoreHashNode* getOptionHash() const;

    DLLLOCAL DBIDriver(struct qore_dbi_private* p);
    DLLLOCAL ~DBIDriver();
};

struct qore_dbi_dlist_private;

//! this class is used to register and find DBI drivers loaded in qore
/**
    this class will all use the ModuleManager to try and load a driver if it is not already loaded when find() is called
    @see ModuleManager
*/
class DBIDriverList {
    friend class qore_dbi_driver_list_ops;
private:
    //! private implementation
    struct qore_dbi_dlist_private *priv;

public:
    //! registers a new DBI driver
    /**
        @param name the name of the driver (ex: "oracle")
        @param methods the list of methods the driver supports
        @param caps the capabilities the driver supports

        @return the DBIDriver object created
    */
    DLLEXPORT DBIDriver* registerDriver(const char* name, const qore_dbi_method_list &methods, int caps);

    //! finds a driver, will try to load the driver using the ModuleManager if no such driver is already present
    /**
        @param name the name of the driver to find (or load)

        @return the DBIDriver found or 0 if not found and was not loaded

        @note a name that is not a valid driver name (one that has other characters than ASCII letters, digits,
        \c '_' and \c '-', such as a datasource string or a path) is not looked up or loaded, and nullptr is returned
        without an exception (since %Qore 3.0)

        @see ModuleManager
    */
    DLLEXPORT DBIDriver* find(const char* name) const;

    //! finds a driver, will try to load the driver using the ModuleManager if no such driver is already present
    /**
        @param name the name of the driver to find (or load)
        @param xsink Qore-language exceptions saved here if any occur

        @return the DBIDriver found or 0 if not found and was not loaded

        @note a name that is not a valid driver name (one that has other characters than ASCII letters, digits,
        \c '_' and \c '-', such as a datasource string or a path) is not looked up or loaded, and nullptr is returned
        without an exception (since %Qore 3.0)

        @see ModuleManager
    */
    DLLEXPORT DBIDriver* find(const char* name, ExceptionSink* xsink) const;

    DLLLOCAL DBIDriverList();
    DLLLOCAL ~DBIDriverList();
};

//! list of DBI drivers currently reigsted by the Qore library
DLLEXPORT extern DBIDriverList DBI;

//! parses a datasource string and returns a hash of the component parts
/** @param ds the datasource string in the default encoding; the strings of the hash returned are in the default
    encoding, in which a datasource keeps its connection values (ex: Datasource::setPendingDBName())

    @note the exception raised for a string that cannot be parsed does not show the string, which can contain a user
    name, a password and a database name; only its driver name is shown (since %Qore 3.0)
*/
DLLEXPORT QoreHashNode* parseDatasource(const char* ds, ExceptionSink* xsink);

//! builds a datasource connection string from a hash of component parts
/** @param h the hash with datasource configuration keys: type (required), user, pass, db, charset, host, port, options
    @param xsink Qore-language exceptions are stored here

    @return the datasource connection string

    @since Qore 3.0
*/
DLLEXPORT QoreStringNode* makeConfigString(const QoreHashNode* h, ExceptionSink* xsink);

//! concatenates a numeric value to the QoreString from the value
DLLEXPORT void DBI_concat_numeric(QoreString* str, QoreValue v);

//! concatenates a string value to the QoreString from the value
/** NOTE: no escaping is done here
    this function is most useful for table prefixes, etc in queries
*/
DLLEXPORT int DBI_concat_string(QoreString* str, QoreValue v, ExceptionSink* xsink);

#endif  // _QORE_DBI_H
