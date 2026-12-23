/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_dbi_private.h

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

#ifndef _QORE_QORE_DBI_PRIVATE_H
#define _QORE_QORE_DBI_PRIVATE_H

#include <qore/QoreColumnarResult.h>

#include <atomic>
#include <map>

// internal DBI definitions
typedef std::map<int, void*> dbi_method_list_t;
struct DbiOptInfo {
    const char* desc = nullptr;
    const QoreTypeInfo *typeInfo = nullptr;
    //! the option flags (QDBI_OPT_SENSITIVE, QDBI_OPT_DESTINATION)
    int flags = 0;
    //! true if the driver registered the option with the variant of registerOption() with option flags, which
    //! decides whether the option is sensitive; an option registered without flags counts as undeclared (qore#7070)
    bool declared = false;

    DLLLOCAL DbiOptInfo() {
    }

    DLLLOCAL DbiOptInfo(const char* d, const QoreTypeInfo* t, int f = 0, bool decl = false) : desc(d), typeInfo(t),
            flags(f), declared(decl) {
    }

    //! returns true if the value of the option is sensitive (qore#7070)
    DLLLOCAL bool isSensitive() const {
        return flags & QDBI_OPT_SENSITIVE;
    }

    //! returns true if the option chooses the connection target (qore#8343)
    DLLLOCAL bool isDestination() const {
        return flags & QDBI_OPT_DESTINATION;
    }
};
typedef std::map<const char*, DbiOptInfo, ltcstrcase> dbi_opt_map_t;

//! returns true if the name of a DBI option can name a credential or a connection string or URL that can embed one
//! (qore#7070, qore#8811); the value of such an option is never shown in a masked form of a datasource
DLLLOCAL bool q_dbi_option_name_is_sensitive(const char* key);

#ifdef DEBUG
//! the option name rule without one of its entries, for the test of the rule in debug builds (qore#8811)
/** @param key the name of the option
    @param list the name of a list of the rule (a key of q_dbi_option_name_rule_hash())
    @param entry the entry of the list that is left out

    @return 1 if the name names a credential under the rule without the entry, 0 if not, -1 if the list or the entry
    does not exist
*/
DLLLOCAL int q_dbi_option_name_is_sensitive_without(const char* key, const char* list, const char* entry);

//! returns the lists of the option name rule: the name of each list to its entries, for the test of the rule in debug
//! builds (qore#8811)
DLLLOCAL QoreHashNode* q_dbi_option_name_rule_hash();
#endif

struct dbi_driver_stmt {
    q_dbi_stmt_prepare_t prepare = nullptr;
    q_dbi_stmt_prepare_raw_t prepare_raw = nullptr;
    q_dbi_stmt_bind_t bind = nullptr,
        bind_placeholders = nullptr,
        bind_values = nullptr;
    q_dbi_stmt_exec_t exec = nullptr,
        exec_describe = nullptr;
    q_dbi_stmt_fetch_row_t fetch_row = nullptr;
    q_dbi_stmt_fetch_rows_t fetch_rows = nullptr;
    q_dbi_stmt_fetch_columns_t fetch_columns = nullptr;
    q_dbi_stmt_fetch_columnar_t fetch_columnar = nullptr;
    q_dbi_stmt_fetch_row_t describe = nullptr;
    q_dbi_stmt_next_t next = nullptr;
    q_dbi_stmt_define_t define = nullptr;
    q_dbi_stmt_close_t close = nullptr,
        free = nullptr;
    q_dbi_stmt_affected_rows_t affected_rows = nullptr;
    q_dbi_stmt_get_output_t get_output = nullptr;
    q_dbi_stmt_get_output_rows_t get_output_rows = nullptr;

    DLLLOCAL dbi_driver_stmt() {
    }
};

struct dbi_driver_opt {
    q_dbi_option_set_t set = nullptr;
    q_dbi_option_get_t get = nullptr;

    DLLLOCAL dbi_driver_opt() {
    }
};

struct DBIDriverFunctions {
    q_dbi_open_t open = nullptr;
    q_dbi_close_t close = nullptr;
    // called instead of "close" when registered
    q_dbi_close_sink_t close_sink = nullptr;
    q_dbi_select_t select = nullptr;
    q_dbi_select_rows_t selectRows = nullptr;
    q_dbi_select_typed_t selectTyped = nullptr;
    q_dbi_select_rows_typed_t selectRowsTyped = nullptr;
    q_dbi_select_columnar_t selectColumnar = nullptr;
    q_dbi_select_row_t selectRow = nullptr;
    q_dbi_exec_t execSQL = nullptr;
    q_dbi_execraw_t execRawSQL = nullptr;
    q_dbi_describe_t describe = nullptr;
    q_dbi_commit_t commit = nullptr;
    q_dbi_rollback_t rollback = nullptr;
    q_dbi_begin_transaction_t begin_transaction = nullptr; // for DBI drivers that require explicit transaction starts
    q_dbi_get_server_version_t get_server_version = nullptr;
    q_dbi_get_client_version_t get_client_version = nullptr;
    q_dbi_get_driver_real_name_t get_driver_real_name = nullptr;
    q_dbi_bulk_load_begin_t bulk_load_begin = nullptr;
    q_dbi_bulk_load_rows_t bulk_load_rows = nullptr;
    q_dbi_bulk_load_end_t bulk_load_end = nullptr;
    //! the destinations of a connection, for the sandbox (qore#5747)
    q_dbi_get_connect_targets_t get_connect_targets = nullptr;

    dbi_driver_stmt stmt;
    dbi_driver_opt opt;

    DLLLOCAL DBIDriverFunctions() {
    }
};

// helper class that will edit argument lists and convert number values to floats if the driver does not support the "number" type (QoreNumberNode)
class DbiArgHelper {
protected:
    const QoreListNode* orig;
    QoreListNode* nl;
    ExceptionSink* xsink;

public:
    DLLLOCAL DbiArgHelper(const QoreListNode* ol, bool numeric, ExceptionSink* xs);

    DLLLOCAL ~DbiArgHelper() {
        if (nl)
            nl->deref(xsink);
    }

    DLLLOCAL const QoreListNode* get() const {
        return nl ? nl : orig;
    }

    DLLLOCAL const QoreListNode* operator*() const {
        return nl ? nl : orig;
    }
};

struct OptInputHelper {
    ExceptionSink* xsink;
    QoreValue val{};
    bool tmp;

    DLLLOCAL OptInputHelper(ExceptionSink* xs, const qore_dbi_private& driver, const char* opt, bool set = false, const QoreValue v = QoreValue());

    DLLLOCAL ~OptInputHelper() {
        if (tmp)
            val.discard(xsink);
    }

    DLLLOCAL operator bool() const {
        assert(xsink);
        return !*xsink;
    }
};

//! marks that the stored options of a datasource are applied to a connection that is being opened, for its scope
/** While it exists, Datasource::getOptionRestrictions() and Datasource::getOptionPolicyManagerRef() report the stored
    setter of an option, not the setter of a value that is being set (see qore_ds_private::getOptionSetter())
*/
class QoreDsApplyStoredOptionsHelper {
public:
    DLLLOCAL QoreDsApplyStoredOptionsHelper(const Datasource& ds);
    DLLLOCAL ~QoreDsApplyStoredOptionsHelper();

    QoreDsApplyStoredOptionsHelper(const QoreDsApplyStoredOptionsHelper&) = delete;
    QoreDsApplyStoredOptionsHelper& operator=(const QoreDsApplyStoredOptionsHelper&) = delete;

private:
    const Datasource& ds;
};

//! returns true if \a name is the entry that Datasource::setOption() created for a new option while it is set
/** The entry has no value until the value is kept; see qore_ds_private::prepareOption()
*/
DLLLOCAL bool qore_ds_is_option_placeholder(const Datasource& ds, const char* name);

//! true once a sandbox refused SQL text to the code that it governs (see QoreSandboxManager::setRawSqlPolicy());
//! until then no caller is checked (qore#9135)
DLLLOCAL extern std::atomic<bool> qore_raw_sql_denied;

//! raises DB-SANDBOX-ERROR and returns -1 if the code that gives SQL text may not give it (qore#9135)
/** The code may give it if the sandboxes that govern it allow it (qore_caller_program_allows_raw_sql()), or if the
    code that called the builtin that gives the SQL text is the code of a library module (the library writes its SQL
    itself or decides itself what SQL text it takes from its caller); fails closed
*/
DLLLOCAL int qore_check_caller_raw_sql_intern(ExceptionSink* xsink);

//! the one check of SQL text given to a connection or a statement (qore#9135): free while no sandbox refuses it
DLLLOCAL inline int qore_check_caller_raw_sql(ExceptionSink* xsink) {
    return qore_raw_sql_denied.load(std::memory_order_acquire) ? qore_check_caller_raw_sql_intern(xsink) : 0;
}

//! returns true if the bytes are only an SQL name, with an optional schema (qore#9135)
/** A name of at most 256 bytes of ASCII letters, digits, underscores and dollar signs that does not start with a
    digit or a dollar sign, with an optional schema of the same form before one dot, as SqlUtil's
    sqlutil_sql_name_is_structured() accepts it (ex: \c "t", \c "app.t_1"); quotes, spaces and any other byte are
    refused
*/
DLLLOCAL bool qore_is_plain_sql_name(const char* p, size_t len);

//! raises DB-SANDBOX-ERROR and returns -1 if the code that gives the names of a native bulk load may not give them
//! (qore#9135)
/** The driver writes the table and column names into the SQL of the bulk load as they are, so code that may not give
    SQL text (see qore_check_caller_raw_sql_intern()) gives only names that qore_is_plain_sql_name() accepts; the
    code of a library module gives any names.  A column that is not a string is refused too; fails closed
*/
DLLLOCAL int qore_check_caller_sql_names_intern(const QoreString* table, const QoreListNode* columns,
        ExceptionSink* xsink);

//! the check of the names of a native bulk load (qore#9135): free while no sandbox refuses SQL text
DLLLOCAL inline int qore_check_caller_sql_names(const QoreString* table, const QoreListNode* columns,
        ExceptionSink* xsink) {
    return qore_raw_sql_denied.load(std::memory_order_acquire)
        ? qore_check_caller_sql_names_intern(table, columns, xsink)
        : 0;
}

struct qore_dbi_private {
    const char* name;
    int caps;
    DBIDriverFunctions f;
    dbi_opt_map_t omap;

    DLLLOCAL qore_dbi_private(const char* nme, const qore_dbi_mlist_private& methods, int cps);

    DLLLOCAL bool hasStatementAPI() const {
        return caps & DBI_CAP_HAS_STATEMENT;
    }

    DLLLOCAL int init(Datasource* ds, ExceptionSink* xsink) const {
        assert(xsink);
        // the connection is opened with the stored options, so the driver judges each of them by its stored setter,
        // also while an option is being set on the datasource (a driver that reconnects from its option-setting
        // function): the pending setter belongs to the new value, which is not given to this connection (qore#5741)
        QoreDsApplyStoredOptionsHelper stored_options(*ds);
        int rc = f.open(ds, xsink);
        assert((!rc && !*xsink) || (rc && *xsink));
        // set option if init was successful
        if (!rc && f.opt.set) {
            // true once the connection has been closed
            bool closed = false;
            try {
                ConstHashIterator hi(ds->getConnectOptions());
                while (hi.next()) {
                    // the entry of an option that is being set and that has no value yet (a connection opened by the
                    // driver while it is given the value) is not an option value (qore#5741)
                    if (qore_ds_is_option_placeholder(*ds, hi.getKey())) {
                        continue;
                    }
                    f.opt.set(ds, hi.getKey(), hi.get(), xsink);
                    if (*xsink) {
                        // the connection cannot be used as configured, and the datasource stays closed: the driver
                        // closes it here, otherwise the next open or the datasource's destruction would leave it
                        // behind; the option error is the one reported, so an error closing the connection is a
                        // warning event
                        ExceptionSink close_xsink;
                        // a close that fails with std::bad_alloc has called the driver, which releases the connection
                        // in every case (memory for the error that it raises can fail): it is not closed again below
                        // (qore#8772)
                        try {
                            close(ds, &close_xsink);
                        } catch (...) {
                            closed = true;
                            close_xsink.clear();
                            throw;
                        }
                        closed = true;
                        reportCloseWarnings(ds, close_xsink);
                        return -1;
                    }
                }
            } catch (const std::bad_alloc&) {
                // the datasource stays closed also when memory cannot be allocated while the options are set (the
                // driver raising its error, for example), so the connection is closed here too; the allocation
                // failure is the error reported, so an error closing the connection is discarded (qore#8772)
                if (!closed) {
                    ExceptionSink close_xsink;
                    close(ds, &close_xsink);
                    close_xsink.clear();
                }
                throw;
            }
        }
        return rc;
    }

    //! closes the connection; the connection is closed after the call in every case
    /** @return 0 for OK, -1 if the driver reported an error closing the connection, which was added to \a xsink
    */
    DLLLOCAL int close(Datasource* ds, ExceptionSink* xsink) const;

    //! reports the errors in \a xsink, raised closing a connection, as DBI warning events on the datasource's queue
    /** used where no caller can receive an error closing the connection, or where the close only cleans up after an
        error that is already being reported; the errors are discarded if the datasource has no event queue, and
        \a xsink is empty after the call
    */
    DLLLOCAL static void reportCloseWarnings(Datasource* ds, ExceptionSink& xsink);

    //! posts the errors in \a xsink as DBI warning events on the datasource's queue; see reportCloseWarnings()
    DLLLOCAL static void reportCloseWarningsIntern(Datasource* ds, ExceptionSink& xsink);

    DLLLOCAL QoreValue select(Datasource* ds, const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) const {
        DbiArgHelper dargs(args, (caps & DBI_CAP_HAS_NUMBER_SUPPORT), xsink);
        return f.select(ds, sql, *dargs, xsink);
    }

    DLLLOCAL QoreValue selectRows(Datasource* ds, const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) const {
        DbiArgHelper dargs(args, (caps & DBI_CAP_HAS_NUMBER_SUPPORT), xsink);
        return f.selectRows(ds, sql, *dargs, xsink);
    }

    DLLLOCAL QoreValue selectTyped(Datasource* ds, const QoreString* sql, const QoreListNode* args,
            ExceptionSink* xsink) const {
        DbiArgHelper dargs(args, (caps & DBI_CAP_HAS_NUMBER_SUPPORT), xsink);
        if (f.selectTyped) {
            return f.selectTyped(ds, sql, *dargs, xsink);
        }

        ValueHolder res(f.select(ds, sql, *dargs, xsink), xsink);
        if (*xsink || res->getType() != NT_HASH) {
            return res.release();
        }

        QoreHashNode* rv = qore_dbi_make_typed_select_result(ds, res->get<const QoreHashNode>(), nullptr, xsink);
        return rv ? QoreValue(rv) : QoreValue();
    }

    DLLLOCAL QoreValue selectRowsTyped(Datasource* ds, const QoreString* sql, const QoreListNode* args,
            ExceptionSink* xsink) const {
        DbiArgHelper dargs(args, (caps & DBI_CAP_HAS_NUMBER_SUPPORT), xsink);
        if (f.selectRowsTyped) {
            return f.selectRowsTyped(ds, sql, *dargs, xsink);
        }

        ValueHolder res(f.selectRows(ds, sql, *dargs, xsink), xsink);
        if (*xsink || res->getType() != NT_LIST) {
            return res.release();
        }

        QoreListNode* rv = qore_dbi_make_typed_select_rows_result(ds, res->get<const QoreListNode>(), nullptr, xsink);
        return rv ? QoreValue(rv) : QoreValue();
    }

    DLLLOCAL QoreColumnarResult* selectColumnar(Datasource* ds, const QoreString* sql, const QoreListNode* args,
            ExceptionSink* xsink) const {
        DbiArgHelper dargs(args, (caps & DBI_CAP_HAS_NUMBER_SUPPORT), xsink);
        if (f.selectColumnar) {
            return f.selectColumnar(ds, sql, *dargs, xsink);
        }

        ValueHolder res(f.select(ds, sql, *dargs, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        return qore_columnar_result_from_value(*res, nullptr, "DBI select() compatibility fallback", xsink);
    }

    DLLLOCAL QoreHashNode* selectRow(Datasource* ds, const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) const {
        DbiArgHelper dargs(args, (caps & DBI_CAP_HAS_NUMBER_SUPPORT), xsink);

        if (f.selectRow) {
            return f.selectRow(ds, sql, *dargs, xsink);
        }

        // the driver has no native selectRow(): its selectRows() runs the statement, and the result is checked as
        // the drivers' native selectRow() methods check theirs; the result depends on the SQL and on the driver, so
        // it is never asserted (qore#9146)
        ValueHolder res(f.selectRows(ds, sql, *dargs, xsink), xsink);
        if (*xsink || !res) {
            return nullptr;
        }

        qore_type_t t = res->getType();
        // a hash is a single row
        if (t == NT_HASH) {
            return res.releaseAs<QoreHashNode>();
        }
        if (t != NT_LIST) {
            xsink->raiseException("DBI-SELECT-ROW-ERROR", "the %s driver returned a value of type \"%s\" for the SQL "
                "passed to selectRow(); expecting a list of rows", name, res->getFullTypeName());
            return nullptr;
        }

        // the list is not changed: the driver can keep a reference to it
        const QoreListNode* l = res->get<const QoreListNode>();
        size_t size = l->size();
        if (!size) {
            return nullptr;
        }
        if (size > 1) {
            xsink->raiseException("DBI-SELECT-ROW-ERROR", "SQL passed to selectRow() returned more than 1 row (%zu rows "
                "in result set)", size);
            return nullptr;
        }
        QoreValue row = l->retrieveEntry(0);
        if (row.isNothing()) {
            return nullptr;
        }
        if (row.getType() != NT_HASH) {
            xsink->raiseException("DBI-SELECT-ROW-ERROR", "the %s driver returned a row of type \"%s\" for the SQL "
                "passed to selectRow(); expecting a hash", name, row.getFullTypeName());
            return nullptr;
        }
        return row.get<const QoreHashNode>()->hashRefSelf();
    }

    DLLLOCAL QoreValue execSQL(Datasource* ds, const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) const {
        DbiArgHelper dargs(args, (caps & DBI_CAP_HAS_NUMBER_SUPPORT), xsink);
        return f.execSQL(ds, sql, *dargs, xsink);
    }

    DLLLOCAL QoreValue execRawSQL(Datasource* ds, const QoreString* sql, ExceptionSink* xsink) const {
        if (!f.execRawSQL) {
            xsink->raiseException("DBI-EXEC-RAW-SQL-ERROR", "this driver does not implement the Datasource::execRawSQL() method");
            return QoreValue();
        }
        return f.execRawSQL(ds, sql, xsink);
    }

    DLLLOCAL int bulkLoadBegin(Datasource* ds, const QoreString* table, const QoreListNode* columns,
            const QoreHashNode* options, ExceptionSink* xsink) const {
        assert(f.bulk_load_begin);
        return f.bulk_load_begin(ds, table, columns, options, xsink);
    }

    DLLLOCAL int bulkLoadRows(Datasource* ds, const QoreHashNode* rows, ExceptionSink* xsink) const {
        assert(f.bulk_load_rows);
        return f.bulk_load_rows(ds, rows, xsink);
    }

    DLLLOCAL int bulkLoadEnd(Datasource* ds, bool success, ExceptionSink* xsink) const {
        assert(f.bulk_load_end);
        return f.bulk_load_end(ds, success, xsink);
    }

    DLLLOCAL QoreHashNode* describe(Datasource* ds, const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
        if (!f.describe) {
            xsink->raiseException("DBI-DESCRIBE-ERROR", "this driver does not implement the Datasource::describe() method");
            return nullptr;
        }
        DbiArgHelper dargs(args, (caps & DBI_CAP_HAS_NUMBER_SUPPORT), xsink);
        return f.describe(ds, sql, *dargs, xsink);
    }

    DLLLOCAL int commit(Datasource* ds, ExceptionSink* xsink) const {
        return f.commit(ds, xsink);
    }

    DLLLOCAL int rollback(Datasource* ds, ExceptionSink* xsink) const {
        return f.rollback(ds, xsink);
    }

    DLLLOCAL int beginTransaction(Datasource* ds, ExceptionSink* xsink) const {
        if (f.begin_transaction)
            return f.begin_transaction(ds, xsink);
        return 0; // 0 = OK
    }

    //! returns true if the server does not commit a statement in autocommit mode by itself
    /** Such a driver has no method to start a transaction: the server starts one with each statement, and the library
        commits it
    */
    DLLLOCAL bool commitsInLibrary() const {
        return !f.begin_transaction;
    }

    DLLLOCAL int autoCommit(Datasource* ds, ExceptionSink* xsink) const {
        // if the driver does not require explicit "begin" statements to
        // start a transaction, then we have to explicitly call "commit" here
        if (!f.begin_transaction)
            return f.commit(ds, xsink);

        return 0; // 0 = OK
    }

    DLLLOCAL QoreValue getServerVersion(Datasource* ds, ExceptionSink* xsink) const {
        if (f.get_server_version)
            return f.get_server_version(ds, xsink);
        return QoreValue();
    }

    DLLLOCAL QoreValue getClientVersion(const Datasource* ds, ExceptionSink* xsink) const {
        if (f.get_client_version)
            return f.get_client_version(ds, xsink);
        return QoreValue();
    }

    DLLLOCAL QoreStringNode* getDriverRealName(Datasource* ds, ExceptionSink* xsink) const {
        if (f.get_driver_real_name) {
            return f.get_driver_real_name(ds, xsink);
        }
        return new QoreStringNode(ds->getDriverName());
    }

    DLLLOCAL int getCaps() const {
        return caps;
    }

    DLLLOCAL QoreListNode* getCapList() const;

    DLLLOCAL bool hasExecDefine() const {
        return (bool)f.stmt.exec_describe;
    }

    DLLLOCAL int stmt_prepare(SQLStatement* stmt, const QoreString& str, const QoreListNode* args, ExceptionSink* xsink) const {
        DbiArgHelper dargs(args, (caps & DBI_CAP_HAS_NUMBER_SUPPORT), xsink);
        return f.stmt.prepare(stmt, str, *dargs, xsink);
    }

    DLLLOCAL int stmt_prepare_raw(SQLStatement* stmt, const QoreString& str, ExceptionSink* xsink) const {
        return f.stmt.prepare_raw(stmt, str, xsink);
    }

    DLLLOCAL int stmt_bind(SQLStatement* stmt, const QoreListNode& l, ExceptionSink* xsink) const {
        return f.stmt.bind(stmt, l, xsink);
    }

    DLLLOCAL int stmt_bind_placeholders(SQLStatement* stmt, const QoreListNode& l, ExceptionSink* xsink) const {
        if (!f.stmt.bind_placeholders) {
            xsink->raiseException("SQLSTATEMENT-BIND-PLACEHOLDERS-ERROR", "the '%s' driver does not require placeholder buffer specifications so the SQLStatement::bindPlaceholders() method is not supported", name);
            return -1;
        }

        return f.stmt.bind_placeholders(stmt, l, xsink);
    }

    DLLLOCAL int stmt_bind_values(SQLStatement* stmt, const QoreListNode& l, ExceptionSink* xsink) const {
        return f.stmt.bind_values(stmt, l, xsink);
    }

    DLLLOCAL int stmt_define(SQLStatement* stmt, ExceptionSink* xsink) const {
        return f.stmt.define(stmt, xsink);
    }

    DLLLOCAL int stmt_exec_describe(SQLStatement* stmt, ExceptionSink* xsink) const {
        assert(f.stmt.exec_describe);
        return f.stmt.exec_describe(stmt, xsink);
    }

    DLLLOCAL int stmt_exec(SQLStatement* stmt, ExceptionSink* xsink) const {
        return f.stmt.exec(stmt, xsink);
    }

    DLLLOCAL int stmt_affected_rows(SQLStatement* stmt, ExceptionSink* xsink) const {
        return f.stmt.affected_rows(stmt, xsink);
    }

    DLLLOCAL QoreHashNode* stmt_get_output(SQLStatement* stmt, ExceptionSink* xsink) const {
        return f.stmt.get_output(stmt, xsink);
    }

    DLLLOCAL QoreHashNode* stmt_get_output_rows(SQLStatement* stmt, ExceptionSink* xsink) const {
        return f.stmt.get_output_rows(stmt, xsink);
    }

    DLLLOCAL QoreHashNode* stmt_fetch_row(SQLStatement* stmt, ExceptionSink* xsink) const {
        return f.stmt.fetch_row(stmt, xsink);
    }

    DLLLOCAL QoreListNode* stmt_fetch_rows(SQLStatement* stmt, int rows, ExceptionSink* xsink) const {
        return f.stmt.fetch_rows(stmt, rows, xsink);
    }

    DLLLOCAL QoreHashNode* stmt_fetch_columns(SQLStatement* stmt, int rows, ExceptionSink* xsink) const {
        return f.stmt.fetch_columns(stmt, rows, xsink);
    }

    DLLLOCAL QoreColumnarResult* stmt_fetch_columnar(SQLStatement* stmt, int rows, ExceptionSink* xsink) const {
        if (f.stmt.fetch_columnar) {
            return f.stmt.fetch_columnar(stmt, rows, xsink);
        }

        ReferenceHolder<QoreHashNode> columns(f.stmt.fetch_columns(stmt, rows, xsink), xsink);
        if (*xsink || !columns) {
            return nullptr;
        }
        return QoreColumnarResult::fromColumnHash(*columns, nullptr, xsink);
    }

    DLLLOCAL QoreHashNode* stmt_describe(SQLStatement* stmt, ExceptionSink* xsink) const {
        if (!f.stmt.describe) {
            xsink->raiseException("DBI-DESCRIBE-ERROR", "this driver does not implement the SQLStatement::describe() method");
            return nullptr;
        }
        return f.stmt.describe(stmt, xsink);
    }

    DLLLOCAL bool stmt_next(SQLStatement* stmt, ExceptionSink* xsink) const {
        return f.stmt.next(stmt, xsink);
    }

    DLLLOCAL int stmt_close(SQLStatement* stmt, ExceptionSink* xsink) const {
        return f.stmt.close(stmt, xsink);
    }

    DLLLOCAL int stmt_free(SQLStatement* stmt, ExceptionSink* xsink) const {
        return f.stmt.free ? f.stmt.free(stmt, xsink) : 0;
    }

    //! sets an option on an open connection; the option and its value have already been validated with OptInputHelper
    /** @return the driver's return value; a driver that refuses the value raises an exception in \a xsink
    */
    DLLLOCAL int opt_set_validated(Datasource* ds, const char* opt, const QoreValue val, ExceptionSink* xsink) const {
        return f.opt.set(ds, opt, val, xsink);
    }

    DLLLOCAL QoreValue opt_get(const Datasource* ds, const char* opt, ExceptionSink* xsink) {
        OptInputHelper oh(xsink, *this, opt);
        if (!oh)
            return QoreValue();

        return f.opt.get(ds, opt);
    }

    DLLLOCAL QoreHashNode* getOptionHash(const Datasource* ds) const {
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);

        for (dbi_opt_map_t::const_iterator i = omap.begin(), e = omap.end(); i != e; ++i) {
            ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
            h->setKeyValue("desc", new QoreStringNode(i->second.desc), 0);
            h->setKeyValue("type", new QoreStringNode(QoreTypeInfo::getName(i->second.typeInfo)), 0);
            h->setKeyValue("sensitive", i->second.isSensitive(), 0);
            h->setKeyValue("showable", isShowable(i->first, i->second), 0);
            h->setKeyValue("value", f.opt.get(ds, i->first), 0);

            rv->setKeyValue(i->first, h.release(), 0);
        }
        return rv.release();
    }

    DLLLOCAL QoreHashNode* getOptionHash() const {
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), nullptr);

        for (dbi_opt_map_t::const_iterator i = omap.begin(), e = omap.end(); i != e; ++i) {
            ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
            h->setKeyValue("desc", new QoreStringNode(i->second.desc), 0);
            h->setKeyValue("type", new QoreStringNode(QoreTypeInfo::getName(i->second.typeInfo)), 0);
            h->setKeyValue("sensitive", i->second.isSensitive(), 0);
            h->setKeyValue("showable", isShowable(i->first, i->second), 0);

            rv->setKeyValue(i->first, h.release(), 0);
        }
        return rv.release();
    }

    //! returns true if the setter of an option counts as code that chose the connection target (qore#8343)
    /** Fail-closed: for a driver that does not declare @ref DBI_CAP_DESTINATION_OPTIONS, every option counts, as does
        an option that the driver does not register (a defensive backstop: the library refuses to set such an option);
        otherwise the options that it registers with @ref QDBI_OPT_DESTINATION count, as do the options that it
        registers without option flags (the variant of registerOption() without flags makes no decision about them,
        as for their sensitivity)
    */
    DLLLOCAL bool isDestinationOption(const char* opt) const {
        if (!(getCaps() & DBI_CAP_DESTINATION_OPTIONS)) {
            return true;
        }
        dbi_opt_map_t::const_iterator i = omap.find(opt);
        return i == omap.end() || !i->second.declared || i->second.isDestination();
    }

    //! returns true if the value of the option can be shown in a masked description of a datasource
    /** Fail-closed: only an option that the driver registers with option flags (the variant of
        qore_dbi_method_list::registerOption() with flags, which decides whether the option is sensitive) without
        @ref QDBI_OPT_SENSITIVE can be shown; an option registered without flags, and an option that the driver does
        not register (a defensive backstop: the library refuses to set such an option), is treated as sensitive
        (qore#7070); the option name rule is applied to the name that the driver registered, as in the option
        information, and to the name as given, which the driver matches without case: the value is masked if either
        names a credential (qore#8811)
    */
    DLLLOCAL bool isOptionShowable(const char* opt) const {
        dbi_opt_map_t::const_iterator i = omap.find(opt);
        return i != omap.end() && isShowable(i->first, i->second) && !q_dbi_option_name_is_sensitive(opt);
    }

    //! returns true if the value of an option with the given name and information can be shown (qore#7070)
    /** The option must be registered with option flags, not sensitive, and its name must name no credential (see
        q_dbi_option_name_is_sensitive()); the value itself must still be one that can be shown
    */
    DLLLOCAL static bool isShowable(const char* name, const DbiOptInfo& info) {
        return info.declared && !info.isSensitive() && !q_dbi_option_name_is_sensitive(name);
    }

    DLLLOCAL static qore_dbi_private* get(const DBIDriver& d) {
        return d.priv;
    }
};

#endif
