/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSQLStatement.h

    Qore Programming Language

    Copyright (C) 2006 - 2026 Qore Technologies, s.r.o.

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

#include <qore/Qore.h>
#include "qore/intern/QC_SQLStatement.h"
#include "qore/intern/DatasourceStatementHelper.h"
#include "qore/intern/sql_statement_private.h"
#include "qore/intern/qore_ds_private.h"
#include "qore/intern/qore_dbi_private.h"
#include "qore/intern/DatasourcePool.h"
#include "qore/intern/QoreForkHandlers.h"

const char* QoreSQLStatement::stmt_statuses[] = { "idle", "prepared", "executed", "defined" };

class DBActionHelper {
public:
    QoreSQLStatement& stmt;
    ExceptionSink* xsink;
    bool valid = false;

    // new transaction flag
    bool nt = false;

    // close the statement in the destructor
    bool close = false;

    // the action command
    char cmd;

    // true if the action has no connection to use; it must be ended with helperEndActionNoConnect()
    bool noconn_action = false;

    // true if no connection was made for the action because the statement holds none
    bool no_connection = false;

    // the statement's lock, if it is held for an action that uses no connection
    QoreThreadLock* held_stmt_lock = nullptr;

    // the connection of the action, which this thread holds until the action ends
    Datasource* action_ds = nullptr;

    /** @param connect if false, no connection is made for the action: a closed datasource is not opened (its
        transaction lock is held for the action, as for an open datasource), and a pool does not give the thread a
        connection if it holds none; the helper is then invalid with no exception raised, which noConnection()
        reports, and the statement's lock is held until the helper is destroyed
        @param ends_tx the action ends the transaction: any other action that uses the connection is refused if the
        transaction of the thread was lost
    */
    DLLLOCAL DBActionHelper(QoreSQLStatement& n_stmt, ExceptionSink* n_xsink, char n_cmd = DAH_NOCHANGE,
            bool connect = true, bool ends_tx = false) : stmt(n_stmt), xsink(n_xsink), cmd(n_cmd) {
        if (connect && !ends_tx && stmt.dsh->helperHasLostTransaction()) {
            qore_ds_private::raiseLostTransaction("SQLStatement", xsink);
            return;
        }
        bool connected = true;
        Datasource* newds = connect
            ? stmt.dsh->helperStartAction(xsink, nt)
            : stmt.dsh->helperStartActionNoConnect(xsink, nt, connected);
        // in a child process created with fork(), the statement's driver data from a connection of the parent was given
        // up with that connection: the statement leaves it, and it is prepared again if the action needs it
        stmt.dropInheritedData();
        // the statement's lock is a leaf lock: it is taken once the connection is available, and released before any
        // other lock is taken
        if (!connected) {
            noconn_action = true;
            stmt.stmt_lock.lock();
            // issue #2334: the statement uses a pool connection that another thread holds
            if (stmt.priv->ds && stmt.priv->ds != newds) {
                stmt.stmt_lock.unlock();
                assert(dynamic_cast<DatasourcePool*>(stmt.dsh));
                xsink->raiseException("SQLSTATEMENT-ERROR", "cannot execute an action in another thread with an "
                    "allocated connection from a DatasourcePool");
                return;
            }
            // the statements of a datasource are closed when it is closed, and a pool statement holds driver data
            // only with its connection
            assert(!stmt.priv->data);
            // the statement is not used by any thread now, and the lock is held while this thread reads it
            held_stmt_lock = &stmt.stmt_lock;
            no_connection = true;
            return;
        }
        // issue #2334: the datasource that the statement uses makes it the thread's for the action
        bool other_thread = false;
        bool added = false;
        {
            AutoLocker al(stmt.stmt_lock);
            if (newds && stmt.priv->ds && newds != stmt.priv->ds) {
                other_thread = true;
            } else if (newds) {
                added = !stmt.priv->ds;
                stmt.priv->ds = newds;
            }
        }
        if (other_thread) {
            // can only happen with a DatasourcePool, otherwise the action above will block
            assert(dynamic_cast<DatasourcePool*>(stmt.dsh));
            // raise an exception if we are trying to execute something in another thread
            xsink->raiseException("SQLSTATEMENT-ERROR", "cannot execute an action in another thread with an allocated connection from a DatasourcePool");
            // release the connection back to the pool
            stmt.dsh->helperEndAction(DAH_RELEASE, nt, xsink);
            valid = false;
            return;
        }
        assert(newds || *xsink);
        if (added) {
            qore_ds_private::get(*newds)->addStatement(&n_stmt);
        }

        //printd(5, "DBActionHelper::DBActionHelper() ds: %p new: %p cmd: %s nt: %d xs: %d stmt: %p\n", stmt.priv->ds, newds, DAH_TEXT(cmd), nt, (bool)*xsink, &stmt);
        action_ds = newds;
        valid = (bool)newds;
    }

    DLLLOCAL ~DBActionHelper() {
        if (noconn_action) {
            // the statement's lock is released first, as ending the action can take other locks
            if (held_stmt_lock) {
                held_stmt_lock->unlock();
            }
            stmt.dsh->helperEndActionNoConnect(nt);
            return;
        }

        // if no datasource is currently assigned
        if (!valid) {
            return;
        }

        // this thread set the statement's datasource, and only this thread changes it until the action ends, unless
        // recovery code that a mutation observer ran when the connection was lost ended a transaction, which detaches
        // all statements (qore#8226): the action still holds the connection
        Datasource* ds = stmt.priv->ds;
        if (!ds) {
            qore_ds_private::get(*action_ds)->endObservedAction(false, xsink);
            stmt.dsh->helperEndAction(DAH_RELEASE, nt, xsink);
            return;
        }
        assert(ds == action_ds);

        // A failed action that acquired the connection can give it back if it started no transaction.
        // In autocommit mode even a failed execution can own results or pending work. Release only if
        // the action failed before preparing a driver statement or starting an autocommit statement.
        const bool not_started = nt && cmd == DAH_ACQUIRE && *xsink && !ds->isInTransaction()
            && (!ds->getAutoCommit() || (stmt.status == STMT_IDLE && !stmt.priv->data
                && !qore_ds_private::get(*ds)->autocommit_statement));

        // the statements of a connection that was lost are closed with it
        if ((close || not_started) && ds->isOpen()) {
            assert(cmd == DAH_ACQUIRE);
            // the close after a describe() or a failed action keeps the values bound to the statement, which are bound
            // again when it is prepared again (issue #6690)
            stmt.closeIntern(xsink, true);
        }

        /* release the Datasource if:
            1) the transaction was aborted
            or
            2) the Datasource was acquired for this call, and
                the command was NOCHANGE, meaning, leave the Datasource in the same state it was before the call
            or
            3) the Datasource was acquired for this call, and the call failed before a transaction was started
        */
        if (qore_ds_private::get(*ds)->endObservedAction(nt && cmd == DAH_NOCHANGE, xsink)
                || ds->wasConnectionAborted() || !ds->isOpen() || (nt && (cmd == DAH_NOCHANGE)) || not_started) {
            cmd = DAH_RELEASE;
        }

        //printd(5, "DBActionHelper::~DBActionHelper() ds: %p cmd: %s nt: %d xsink: %d stmt: %p status: %d data: %p\n", stmt.priv->ds, DAH_TEXT(cmd), nt, xsink->isEvent(), &stmt, stmt.status, stmt.priv->data);

        // remove statement from Datasource if the connection is no longer allocated
        // must be executed in the Datasource allocation lock
        if (cmd == DAH_RELEASE) {
            // the statement gives up the connection before the connection is released, so that the thread that gets
            // the connection next does not find the statement still using it
            {
                AutoLocker al(stmt.stmt_lock);
                stmt.priv->ds = nullptr;
            }
            qore_ds_private* dspriv = qore_ds_private::get(*ds);
            //printd(5, "DBActionHelper::~DBActionHelper() old: %p ds: %p removing stmt %p\n", oldds, stmt.priv->ds, &stmt);
            dspriv->removeStatement(&stmt);
        }

        // call end action with the command
        Datasource* end_ds = stmt.dsh->helperEndAction(cmd, nt, xsink, not_started);

        // the statement keeps the connection unless it was released
        assert((cmd == DAH_RELEASE) ? !end_ds : (end_ds == ds));
        if (cmd != DAH_RELEASE && end_ds != ds) {
            AutoLocker al(stmt.stmt_lock);
            stmt.priv->ds = end_ds;
        }
    }

    DLLLOCAL void markClose() {
        assert(!close);
        close = true;
    }

    DLLLOCAL operator bool() const {
        return valid;
    }

    //! returns true if no connection was made because the statement holds none; see the constructor
    DLLLOCAL bool noConnection() const {
        return no_connection;
    }

    DLLLOCAL bool inTransaction() const {
        return valid && !nt;
    }
};

QoreSQLStatement::QoreSQLStatement(Datasource* ds, void* data, DatasourceStatementHelper* dsh, unsigned char status) : SQLStatement(ds, data), dsh(dsh->helperRefSelf()), status(status), data_generation(qore_fork_get_generation()) {
   // the result set that a driver returns has its output
   output_ready = status >= STMT_EXECED;
   qore_ds_private::get(*ds)->setStatementKeepLock(this);
   forkRegister();
}

QoreSQLStatement::~QoreSQLStatement() {
   forkUnregister();
   assert(!priv->data);
}

bool QoreSQLStatement::dropInheritedData() {
    // the data of this process, which only the thread that holds the statement's connection changes, is not read
    const unsigned gen = qore_fork_get_generation();
    if (data_generation.load(std::memory_order_acquire) == gen) {
        return false;
    }
    // a child process created with fork(): the first thread of the child to get here drops the data of the parent;
    // the others wait for it, and no thread of the child uses the statement before
    void* data;
    {
        AutoLocker al(stmt_lock);
        if (data_generation.load(std::memory_order_relaxed) == gen) {
            return false;
        }
        data = priv->data;
        if (data) {
            priv->data = nullptr;
            endResult();
            status = STMT_IDLE;
            // the statement that the child prepares has the values that are bound to this one
            validp = false;
            priv->ds = nullptr;
        }
        data_generation.store(gen, std::memory_order_release);
    }
    if (!data) {
        return false;
    }
    // freed when the process ends; see qore_dbi_keep_abandoned()
    qore_dbi_keep_abandoned(data);
    return true;
}

// binds the values that are bound to the statement to the driver's statement that was just prepared, in the order that
// the driver applied them: bind() sets every position, and the placeholders and values set positions of their own
// (issue #6690)
int QoreSQLStatement::rebindIntern(ExceptionSink* xsink) {
    if (!hasBoundValues()) {
        return 0;
    }
    const qore_dbi_private* drv = qore_dbi_private::get(*priv->ds->getDriver());
    // the driver is given them, so they count for the next bind; see startExecution()
    if (bind_args) {
        given_values = std::max(given_values, bind_args->size());
    }
    if (placeholder_args) {
        given_placeholders = std::max(given_placeholders, placeholder_args->size());
    }
    if (value_args) {
        given_values = std::max(given_values, value_args->size());
    }
    // an error counts also if the driver returns 0
    if ((bind_args && (drv->stmt_bind(this, *bind_args, xsink) || *xsink))
        || (placeholder_args && (drv->stmt_bind_placeholders(this, *placeholder_args, xsink) || *xsink))
        || (value_args && (drv->stmt_bind_values(this, *value_args, xsink) || *xsink))) {
        // the statement is closed with its values, so that the next action prepares it and binds them again
        closeIntern(xsink, true);
        return -1;
    }
    rebound = true;
    return 0;
}

int QoreSQLStatement::checkBound(ExceptionSink* xsink) const {
    if (!bind_failed) {
        return 0;
    }
    xsink->raiseException("SQLSTATEMENT-BIND-ERROR", "the last bind of the statement's %s failed: the statement is not "
        "executed until it is bound again", bind_failed == STMT_BIND_ALL ? "values and placeholders"
            : (bind_failed == STMT_BIND_VALUES ? "values" : "placeholders"));
    return -1;
}

int QoreSQLStatement::checkOutput(const char* action, ExceptionSink* xsink) const {
    if (status != STMT_EXECED || output_ready) {
        return 0;
    }
    // the error of a failed bind says what is to be done
    if (!checkBound(xsink)) {
        xsink->raiseException("SQLSTATEMENT-ERROR", "SQLStatement::%s() called, but the statement has no output: it "
            "was not executed successfully since its last bind, or its connection was lost; execute it first",
            action);
    }
    return -1;
}

int QoreSQLStatement::startExecution(ExceptionSink* xsink) {
    assert(!bind_failed);
    output_ready = false;
    if (!rebound && (getNumValues() < given_values
        || (placeholder_args ? placeholder_args->size() : 0) < given_placeholders)) {
        if (closeIntern(xsink, true) || *xsink || prepareIntern(xsink) || rebindIntern(xsink)) {
            return -1;
        }
    }
    return 0;
}

int QoreSQLStatement::checkStatus(ExceptionSink* xsink, DBActionHelper& dba, int stat, const char* action) {
    //printd(5, "QoreSQLStatement::checkStatus() this: %p stat: %d status: %d action: '%s' ssize: %d\n", this, stat,
    //    status, action, ssize);

    // every action that executes the statement or reads its result is refused after a failed bind: a driver can run
    // the query when the first row is read.  The number of affected rows of an execution that ended stays available
    if (stat > STMT_PREPARED && !(status >= STMT_EXECED && !strcmp(action, "affectedRows")) && checkBound(xsink)) {
        return -1;
    }

    // the driver freed the result with the lost connection
    if (stat > STMT_PREPARED && status >= STMT_EXECED && result_lost) {
        xsink->raiseException("SQLSTATEMENT-ERROR", "SQLStatement::%s() called, but the statement has no result: its "
            "connection was lost; execute it first", action);
        return -1;
    }

    // a method that reads a result does not execute the statement a second time; a description executes nothing
    if (stat > STMT_PREPARED && status < STMT_EXECED && result_ended && strcmp(action, "describe")) {
        xsink->raiseException("SQLSTATEMENT-ERROR", "SQLStatement::%s() called, but the statement has no result: the "
            "result of its last execution has ended; execute it again first", action);
        return -1;
    }

    if (stat != status) {
        if (stat == STMT_IDLE)
            return closeIntern(xsink);

        // Describing a prepared statement must never fall through to execIntern() (qore#10030).
        if (stat == STMT_DEFINED && status < STMT_EXECED && !strcmp(action, "describe")) {
            if (!qore_dbi_private::get(*priv->ds->getDriver())->hasExecDefine()) {
                xsink->raiseException("SQLSTATEMENT-DESCRIBE-ERROR", "the driver cannot describe a prepared "
                    "statement without executing it");
                return -1;
            }
            if (status == STMT_IDLE && str.strlen()) {
                if (prepareIntern(xsink))
                    return -1;
                // the statement is described with the values bound to it (issue #6690)
                if (rebindIntern(xsink)) {
                    return -1;
                }
            }

            if (execDescribeIntern(dba, xsink))
                return -1;

            // make sure the statement is closed to IDLE after defining
            // so the metadata request cannot be mistaken for an execution
            dba.markClose();

            return defineIntern(xsink);
        }

        if (stat > STMT_IDLE && status == STMT_IDLE && str.strlen()) {
            if (prepareIntern(xsink))
                return -1;

            // the statement was closed by a describe() or at the end of a transaction: the values bound to it are bound
            // again (issue #6690)
            if (rebindIntern(xsink)) {
                return -1;
            }

            if (stat == status)
                return 0;
        }

        if (stat == STMT_PREPARED && status == STMT_EXECED)
            return 0;

        if (stat == STMT_PREPARED && status == STMT_DEFINED) {
            // the statement is executed again with the values bound to it; see startBindAll(); if it cannot be prepared
            // again, no method that reads a result executes it
            endResult();
            if (closeIntern(xsink, true)) {
                return -1;
            }
            return prepareIntern(xsink) || rebindIntern(xsink) ? -1 : 0;
        }

        if ((stat == STMT_EXECED || stat == STMT_DEFINED) && status == STMT_PREPARED) {
            if (execIntern(dba, xsink))
                return -1;

            if (stat == status)
                return 0;
        }

        if (stat == STMT_DEFINED && status == STMT_EXECED)
            return defineIntern(xsink);

        xsink->raiseException("SQLSTATEMENT-ERROR", "SQLStatement::%s() called expecting status '%s', but statement "
            "has status '%s'", action, stmt_statuses[stat], stmt_statuses[status]);
        return -1;
    }

    return 0;
}

void QoreSQLStatement::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        //char cmd = DAH_NOCHANGE;
        //printd(5, "QoreSQLStatement::deref() deleting this: %p cmd: %s\n", this, DAH_TEXT(cmd));

        // the statement is removed from its connection first: the connection closes the statements that it holds
        // when its transaction ends, which can happen in another thread for a pool connection; driver data from a
        // connection that an ancestor of this process opened is given up with that connection instead
        Datasource* stmt_ds = nullptr;
        if (!dropInheritedData()) {
            AutoLocker al(stmt_lock);
            stmt_ds = priv->ds;
        }
        if (stmt_ds) {
            if (dsh->helperHeldByCurrentThread(stmt_ds)) {
                // the driver data is closed below in this thread, which holds the connection
                qore_ds_private::get(*stmt_ds)->removeStatement(this);
            } else {
                // the driver data belongs to a connection that this thread does not hold: it is handed to the
                // connection, and the thread holding it closes it when its transaction ends or it releases it
                qore_ds_private::get(*stmt_ds)->adoptStatementData(this);
            }
        }
        closeIntern(xsink);

        dsh->helperDestructor(this, xsink);

        if (prepare_args)
            prepare_args->deref(xsink);
        if (bind_args)
            bind_args->deref(xsink);
        if (placeholder_args)
            placeholder_args->deref(xsink);
        if (value_args)
            value_args->deref(xsink);

        delete this;
    }
}

void QoreSQLStatement::transactionDone(bool clear, bool close, ExceptionSink* xsink) {
    //printd(5, "QoreSQLStatement::transactionDone() this: %p data: %p ds: %p clear: %d\n", this, priv->data, priv->ds, clear);
    // called by the thread that holds the connection, which is the thread that uses the statement; driver data of a
    // connection that an ancestor of this process opened is given up without calling the driver
    if (dropInheritedData()) {
        return;
    }
    if (priv->data) {
        assert(priv->ds);
        // if "close" is set, then we delete the driver's data; the values bound to the statement are kept, and are
        // bound again when it is prepared again
        if (close) {
            endResult();
            qore_dbi_private::get(*priv->ds->getDriver())->stmt_close(this, xsink);
            assert(!priv->data);
            status = STMT_IDLE;
        }
        else { // otherwise, any handles are freed but the local data stays in place
            // the output buffers and the result are among them
            output_ready = false;
            result_lost = true;
            qore_dbi_private::get(*priv->ds->getDriver())->stmt_free(this, xsink);
        }
    }
    // if "clear" is set, then we clear the datasource; another thread reads it with the statement's lock held
    if (clear && priv->ds) {
        AutoLocker al(stmt_lock);
        priv->ds = nullptr;
    }
}

void QoreSQLStatement::discardBoundValues(ExceptionSink* xsink) {
    if (bind_args) {
        bind_args->deref(xsink);
        bind_args = nullptr;
    }
    if (placeholder_args) {
        placeholder_args->deref(xsink);
        placeholder_args = nullptr;
    }
    if (value_args) {
        value_args->deref(xsink);
        value_args = nullptr;
    }
}

void QoreSQLStatement::storeBindArgs(const QoreListNode& l, ExceptionSink* xsink) {
    // bind() sets every position, so the values given to bindPlaceholders() and bindValues() before are replaced
    discardBoundValues(xsink);
    bind_args = l.listRefSelf();
}

int QoreSQLStatement::startBindAll(DBActionHelper& dba, const char* action, ExceptionSink* xsink) {
    if (status == STMT_IDLE || status == STMT_DEFINED) {
        bind_failed = STMT_BIND_ALL;
        discardBoundValues(xsink);
        if (*xsink) {
            return -1;
        }
    }
    return checkStatus(xsink, dba, STMT_PREPARED, action);
}

int QoreSQLStatement::closeIntern(ExceptionSink* xsink, bool keep_values) {
    if (!keep_values) {
        discardBoundValues(xsink);
        result_ended = false;
    }

    // driver data of a connection that an ancestor of this process opened is given up without calling the driver
    if (dropInheritedData() || !priv->data)
        return 0;

    assert(priv->ds);
    int rc = qore_dbi_private::get(*priv->ds->getDriver())->stmt_close(this, xsink);
    assert(!priv->data);
    status = STMT_IDLE;

    return rc;
}

int QoreSQLStatement::prepareArgs(bool n_raw, const QoreString& n_str, const QoreListNode* args, ExceptionSink* xsink) {
    raw = n_raw;
    str = n_str;

    // the values bound to a statement prepared before are not bound to a new one (issue #6690); discarded first, so
    // that a failure below cannot leave them to be bound to the new statement
    discardBoundValues(xsink);
    bind_failed = 0;
    result_ended = false;

    if (prepare_args) {
        prepare_args->deref(xsink);
        if (*xsink) {
            prepare_args = nullptr;
            return -1;
        }
    }

    prepare_args = args ? args->listRefSelf() : nullptr;
    return *xsink ? -1 : 0;
}

int QoreSQLStatement::prepareIntern(ExceptionSink* xsink) {
    //assert(!stmtds);
    given_values = prepare_args ? prepare_args->size() : 0;
    given_placeholders = 0;
    rebound = false;
    output_ready = false;
    result_lost = false;
    const qore_dbi_private* drv = qore_dbi_private::get(*priv->ds->getDriver());
    // the driver does not parse the text given to prepareRaw() for value and placeholder specifications
    int rc = raw ? drv->stmt_prepare_raw(this, str, xsink) : drv->stmt_prepare(this, str, prepare_args, xsink);
    if (!rc) {
        status = STMT_PREPARED;
        data_generation.store(qore_fork_get_generation(), std::memory_order_release);
    }
    else
        // the values are kept for the next try (issue #6690)
        closeIntern(xsink, true);
    return rc;
}

int QoreSQLStatement::prepare(const QoreString& n_str, const QoreListNode* args, ExceptionSink* xsink) {
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return -1;
    }
    DBActionHelper dba(*this, xsink);
    if (!dba)
        return -1;

    if (checkStatus(xsink, dba, STMT_IDLE, "prepare"))
        return -1;

    if (prepareArgs(false, n_str, args, xsink))
        return -1;

    return 0;
}

int QoreSQLStatement::prepareRaw(const QoreString& n_str, ExceptionSink* xsink) {
    // SQL text of code whose sandbox refuses it (qore#9135)
    if (qore_check_caller_raw_sql(xsink)) {
        return -1;
    }
    DBActionHelper dba(*this, xsink);
    if (!dba)
        return -1;

    if (checkStatus(xsink, dba, STMT_IDLE, "prepareRaw"))
        return -1;

    if (prepareArgs(true, n_str, nullptr, xsink))
        return -1;

    return 0;
}

int QoreSQLStatement::bind(const QoreListNode& l, ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return -1;

    if (startBindAll(dba, "bind", xsink)) {
        return -1;
    }

    int rc = bindIntern(STMT_BIND_ALL, l, [&] (const qore_dbi_private& drv) {
        return drv.stmt_bind(this, l, xsink);
    }, xsink);
    // the values are kept to bind them again when the statement is prepared again (issue #6690); bind() sets every
    // position, so the values given to bindPlaceholders() and bindValues() before are replaced
    if (!rc) {
        storeBindArgs(l, xsink);
    }
    return rc;
}

void QoreSQLStatement::discardReplacedArgs(ExceptionSink* xsink) {
    if (bind_args && placeholder_args && value_args) {
        QoreListNode* l = bind_args;
        bind_args = nullptr;
        l->deref(xsink);
    }
}

int QoreSQLStatement::bindPlaceholders(const QoreListNode& l, ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return -1;

    if (checkStatus(xsink, dba, STMT_PREPARED, "bindPlaceholders"))
        return -1;

    int rc = bindIntern(STMT_BIND_PLACEHOLDERS, l, [&] (const qore_dbi_private& drv) {
        return drv.stmt_bind_placeholders(this, l, xsink);
    }, xsink);
    // the values are kept to bind them again when the statement is prepared again (issue #6690)
    if (!rc) {
        if (placeholder_args) {
            placeholder_args->deref(xsink);
        }
        placeholder_args = l.listRefSelf();
        discardReplacedArgs(xsink);
    }
    return rc;
}

int QoreSQLStatement::bindValues(const QoreListNode& l, ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return -1;

    if (checkStatus(xsink, dba, STMT_PREPARED, "bindValues"))
        return -1;

    int rc = bindIntern(STMT_BIND_VALUES, l, [&] (const qore_dbi_private& drv) {
        return drv.stmt_bind_values(this, l, xsink);
    }, xsink);
    // the values are kept to bind them again when the statement is prepared again (issue #6690)
    if (!rc) {
        if (value_args) {
            value_args->deref(xsink);
        }
        value_args = l.listRefSelf();
        discardReplacedArgs(xsink);
    }
    return rc;
}

int QoreSQLStatement::exec(const QoreListNode* args, ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba) {
        return -1;
    }

    // statements from output buffers have no SQL
    if (str.empty()) {
        xsink->raiseException("SQLSTATEMENT-ERROR", "the current statement has no SQL to execute");
        return -1;
    }

    // values given to the call are bound to every position; without them the bindings before must be whole
    const bool bind_values = args && args->size();
    if (!bind_values && checkBound(xsink)) {
        return -1;
    }

    if (bind_values ? startBindAll(dba, "exec", xsink) : checkStatus(xsink, dba, STMT_PREPARED, "exec")) {
        return -1;
    }

    // the values of this call are bound for its execution only: if that fails, a result that ended stays ended
    const bool ended = result_ended;
    if (bind_values) {
        if (bindIntern(STMT_BIND_ALL, *args, [&] (const qore_dbi_private& drv) {
            return drv.stmt_bind(this, *args, xsink);
        }, xsink)) {
            return -1;
        }
        // the values are bound as with bind() (issue #6690)
        storeBindArgs(*args, xsink);
    }

    int rc = execIntern(dba, xsink);
    // a statement that was closed meanwhile has no SQL and no result
    if (rc && ended && !str.empty()) {
        result_ended = true;
    }
    return rc;
}

//! mutation observer admission point for a prepared statement execution
/** Also starts the transaction that the statement's execution puts the datasource in: statementExecuted() marks the
    datasource as in a transaction, so a statement executed outside one starts it with the driver's begin method, as
    Datasource::exec() does; without it, a driver whose server needs an explicit begin (PostgreSQL) ran the statement,
    and every later operation of the "transaction", with autocommit, so a rollback undid nothing and a savepoint was
    refused (qore#9562)

    @param begin starts the transaction: Datasource::beginImplicitTransaction() of the statement's datasource, which
    only the statement (a friend of Datasource) can call

    @return 0 to continue; -1 if the observer rejected the operation or the transaction could not be started, in which
    case the statement must not be executed

    @note prepared statements carry exactly the same declaration as any other operation, because the
    declaration is read from the shared per-datasource mutation context and never from the statement
*/
template <typename B>
static int stmt_mutation_pre(qore_ds_private* dsp, int stmt_class, B begin, ExceptionSink* xsink) {
    if (dsp->observes(stmt_class == SQL_STMT_CLASS_READ ? SQL_MUTATION_MASK_READ : SQL_MUTATION_MASK_EXEC)) {
        SqlMutationEvent ev(SQL_MUTATION_EVENT_PRE_EXEC, stmt_class);
        if (dsp->dispatchMutationEvent(ev, xsink)) {
            return -1;
        }
    }
    if (!dsp->inTransaction() && !dsp->serverAutoCommit()) {
        if (!dsp->getAutoCommit() && begin(xsink)) {
            return -1;
        }
        if (dsp->getMutationCtx() && dsp->dispatchMutationTxBegin(xsink)) {
            // the connection was lost in the observer
            return -1;
        }
    }
    qore_thread_clear_failed_commit(dsp->identity);
    return 0;
}

//! mutation observer result boundary for a prepared statement execution
static void stmt_mutation_post(qore_ds_private* dsp, int stmt_class, int rc, ExceptionSink* xsink) {
    if (!dsp->getMutationCtx()) {
        return;
    }
    const bool failed = rc || *xsink;
    if (dsp->observes(stmt_class == SQL_STMT_CLASS_READ ? SQL_MUTATION_MASK_READ : SQL_MUTATION_MASK_EXEC)) {
        SqlMutationEvent ev(SQL_MUTATION_EVENT_POST_EXEC, stmt_class);
        if (dsp->connection_aborted) {
            ev.outcome = SQL_MUTATION_OUTCOME_LOST_CONNECTION;
            ev.replay_safe = dsp->lostWorkReplaySafe();
        } else {
            ev.outcome = (rc || *xsink) ? SQL_MUTATION_OUTCOME_ERROR : SQL_MUTATION_OUTCOME_OK;
        }
        ev.driver_xsink = xsink;
        dsp->dispatchMutationEvent(ev, xsink);
    }
    if (dsp->mutation_conn_lost) {
        dsp->flushMutationConnectionLost(xsink);
    } else if (dsp->serverAutoCommit() && !dsp->isInterrupted()) {
        // Like Datasource::exec(), a failed statement can be replayed. An error after execution
        // does not establish that the server discarded the work.
        int outcome = failed ? SQL_MUTATION_OUTCOME_ROLLBACK
            : (*xsink ? SQL_MUTATION_OUTCOME_COMMIT_AMBIGUOUS : SQL_MUTATION_OUTCOME_COMMIT);
        dsp->dispatchMutationOutcome(SQL_STMT_CLASS_COMMIT, outcome, failed, xsink, xsink);
    }
}

int QoreSQLStatement::execIntern(DBActionHelper& dba, ExceptionSink* xsink) {
    if (startExecution(xsink)) {
        return -1;
    }

    qore_ds_private* dsp = priv->ds->priv;

    // only the statement, a friend of Datasource, can start the implicit transaction
    auto begin = [this] (ExceptionSink* xs) { return priv->ds->beginImplicitTransaction(xs); };
    if (stmt_mutation_pre(dsp, SQL_STMT_CLASS_STMT_EXEC, begin, xsink)) {
        return -1;
    }

    int rc = qore_dbi_private::get(*priv->ds->getDriver())->stmt_exec(this, xsink);
#ifdef DEBUG
    // a prepared statement carries the same declaration as any other operation, so it reaches the
    // same armed replay-safe boundary; this runs before the status is set so that the statement is
    // left exactly as a driver-side connection abort would leave it
    if (!rc && !*xsink && dsp->dbgCheckArmedFault(SQL_MUTATION_FAULT_AFTER_EXEC, xsink)) {
        rc = -1;
    }
#endif
    if (!rc) {
        status = STMT_EXECED;
        // a driver can return 0 with an error raised
        output_ready = !*xsink;
        result_lost = false;
        result_ended = false;
    }

    //printd(5, "QoreSQLStatement::execIntern() this: %p ds: %p: %s\n", this, priv->ds, str.getBuffer());

    stmt_mutation_post(dsp, SQL_STMT_CLASS_STMT_EXEC, rc, xsink);

    // recovery code run by the observer can have released the connection and closed the statement, which has no result
    // then; an exception has been raised
    if (!priv->ds || dsp->isInterrupted()) {
        return -1;
    }
    dsp->statementExecuted(rc);
    return rc;
}

int QoreSQLStatement::execDescribeIntern(DBActionHelper& dba, ExceptionSink* xsink) {
    if (startExecution(xsink)) {
        return -1;
    }

    qore_ds_private* dsp = priv->ds->priv;

    // only the statement, a friend of Datasource, can start the implicit transaction
    auto begin = [this] (ExceptionSink* xs) { return priv->ds->beginImplicitTransaction(xs); };
    if (stmt_mutation_pre(dsp, SQL_STMT_CLASS_READ, begin, xsink)) {
        return -1;
    }

    int rc = qore_dbi_private::get(*priv->ds->getDriver())->stmt_exec_describe(this, xsink);
    // the output buffers are not filled: output_ready stays false
    if (!rc) {
        status = STMT_EXECED;
        result_lost = false;
    }

    //printd(5, "QoreSQLStatement::execIntern() this: %p ds: %p: %s\n", this, priv->ds, str.getBuffer());

    {
        // Metadata requests can start an implicit transaction and are reported as reads.
        qore_ds_private::UnrecordedWork uw(*dsp, !rc && (!dsp->getAutoCommit()
            || qore_dbi_private::get(*priv->ds->getDriver())->commitsInLibrary()));
        stmt_mutation_post(dsp, SQL_STMT_CLASS_READ, rc, xsink);
    }

    // recovery code run by the observer can have released the connection and closed the statement, which has no result
    // then; an exception has been raised
    if (!priv->ds || dsp->isInterrupted()) {
        return -1;
    }
    dsp->statementExecuted(rc);
    return rc;
}

int QoreSQLStatement::affectedRows(ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return -1;

    if (checkStatus(xsink, dba, STMT_EXECED, "affectedRows"))
        return -1;

    return qore_dbi_private::get(*priv->ds->getDriver())->stmt_affected_rows(this, xsink);
}

QoreHashNode* QoreSQLStatement::getOutput(ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return nullptr;

    if (checkOutput("getOutput", xsink) || checkStatus(xsink, dba, STMT_EXECED, "getOutput"))
        return nullptr;

    return qore_dbi_private::get(*priv->ds->getDriver())->stmt_get_output(this, xsink);
}

QoreHashNode* QoreSQLStatement::getOutputRows(ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return nullptr;

    if (checkOutput("getOutputRows", xsink) || checkStatus(xsink, dba, STMT_EXECED, "getOutputRows"))
        return nullptr;

    return qore_dbi_private::get(*priv->ds->getDriver())->stmt_get_output_rows(this, xsink);
}

bool QoreSQLStatement::next(ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return (validp = false);

    if (checkStatus(xsink, dba, STMT_DEFINED, "next"))
        return (validp = false);

    return (validp = qore_dbi_private::get(*priv->ds->getDriver())->stmt_next(this, xsink));
}

bool QoreSQLStatement::valid() {
    return validp.load(std::memory_order_relaxed);
}

int QoreSQLStatement::define(ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return false;

    if (checkStatus(xsink, dba, STMT_EXECED, "define"))
        return false;

    return defineIntern(xsink);
}

int QoreSQLStatement::defineIntern(ExceptionSink* xsink) {
    int rc = qore_dbi_private::get(*priv->ds->getDriver())->stmt_define(this, xsink);
    if (!rc)
        status = STMT_DEFINED;
    return rc;
}

QoreHashNode* QoreSQLStatement::fetchRow(ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return nullptr;

    if (checkStatus(xsink, dba, STMT_DEFINED, "fetchRow"))
        return nullptr;

    return qore_dbi_private::get(*priv->ds->getDriver())->stmt_fetch_row(this, xsink);
}

QoreListNode* QoreSQLStatement::fetchRows(int rows, ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return nullptr;

    if (checkStatus(xsink, dba, STMT_DEFINED, "fetchRows"))
        return nullptr;

    return qore_dbi_private::get(*priv->ds->getDriver())->stmt_fetch_rows(this, rows, xsink);
}

QoreHashNode* QoreSQLStatement::fetchColumns(int rows, ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return nullptr;

    if (checkStatus(xsink, dba, STMT_DEFINED, "fetchColumns"))
        return nullptr;

    return qore_dbi_private::get(*priv->ds->getDriver())->stmt_fetch_columns(this, rows, xsink);
}

QoreColumnarResult* QoreSQLStatement::fetchColumnar(int rows, ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return nullptr;

    if (checkStatus(xsink, dba, STMT_DEFINED, "fetchColumnar"))
        return nullptr;

    return qore_dbi_private::get(*priv->ds->getDriver())->stmt_fetch_columnar(this, rows, xsink);
}

QoreHashNode* QoreSQLStatement::describe(ExceptionSink* xsink) {
    DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
    if (!dba)
        return nullptr;

    if (checkStatus(xsink, dba, STMT_DEFINED, "describe"))
        return nullptr;

    return qore_dbi_private::get(*priv->ds->getDriver())->stmt_describe(this, xsink);
}

bool QoreSQLStatement::active() const {
    return status.load(std::memory_order_relaxed) != STMT_IDLE;
}

bool QoreSQLStatement::currentThreadInTransaction(ExceptionSink* xsink) {
    // a transaction that was lost with its connection must still be ended
    if (dsh->helperHasLostTransaction()) {
        return true;
    }
    // no connection is made to answer: with a closed datasource, or in a thread that holds no connection of a pool,
    // the thread is in no transaction
    DBActionHelper dba(*this, xsink, DAH_NOCHANGE, false);
    if (!dba) {
        return false;
    }

    return dba.inTransaction();
}

int QoreSQLStatement::close(ExceptionSink* xsink) {
    // values that are bound to a statement without a connection; released after the statement's lock, as releasing them
    // can run a destructor
    ReferenceHolder<QoreListNode> old_bind(xsink);
    ReferenceHolder<QoreListNode> old_placeholders(xsink);
    ReferenceHolder<QoreListNode> old_values(xsink);

    // no connection is made to close the statement: a statement that holds none has no driver data to free, so a
    // closed datasource is not opened again, and a pool does not give the thread a connection, only to close it
    DBActionHelper dba(*this, xsink, DAH_NOCHANGE, false);
    if (!dba) {
        if (!dba.noConnection()) {
            return -1;
        }
        // the statement's lock is held here
        bind_failed = 0;
        result_ended = false;
        old_bind = bind_args;
        bind_args = nullptr;
        old_placeholders = placeholder_args;
        placeholder_args = nullptr;
        old_values = value_args;
        value_args = nullptr;
        return 0;
    }

    bind_failed = 0;
    int rc = closeIntern(xsink);
    // also if data of the parent process was dropped
    result_ended = false;
    return rc;
}

int QoreSQLStatement::commit(ExceptionSink* xsink) {
   // the statement was closed when the connection was lost
   if (dsh->helperEndsLostTransaction()) {
      qore_thread_clear_lost_transaction(dsh->helperGetIdentity());
      return qore_ds_private::raiseLostTransaction("commit", xsink);
   }
   DBActionHelper dba(*this, xsink, DAH_RELEASE, true, true);
   if (!dba)
      return -1;
   if (qore_ds_private::get(*priv->ds)->checkNotInObserver("commit", xsink)) {
      // the statement and the connection stay as they are
      dba.cmd = DAH_NOCHANGE;
      return -1;
   }

   qore_ds_private* dsp = qore_ds_private::get(*priv->ds);
   const bool in_transaction = dsp->inTransaction();
   // the values stay bound to the statement
   endResult();
   int rc = closeIntern(xsink, true);
   // the driver can find that the connection is lost when it closes the statement; the datasource is closed then
   if (dsp->hasLostTransaction() || (in_transaction && !dsp->isopen)) {
      if (dsp->isopen) {
         // the driver connected again: the transaction goes on there without the work that was lost
         dsp->rollbackIntern(xsink);
      } else {
         qore_thread_clear_lost_transaction(dsp->identity);
      }
      return qore_ds_private::raiseLostTransaction("commit", xsink);
   }
   if (dsp->checkRepeatedCommit(xsink)) {
      return -1;
   }
   if (!dsp->isopen) {
      // there was no transaction
      return *xsink ? -1 : 0;
   }
   rc = dsp->commitIntern(xsink);
   //printd(5, "QoreSQLStatement::commit() this: %p ds: %p rc: %d\n", this, priv->ds, rc);
   return rc;
}

int QoreSQLStatement::rollback(ExceptionSink* xsink) {
   // the statement was closed when the connection was lost
   if (dsh->helperEndsLostTransaction()) {
      qore_thread_clear_lost_transaction(dsh->helperGetIdentity());
      return 0;
   }
   DBActionHelper dba(*this, xsink, DAH_RELEASE, true, true);
   if (!dba)
      return -1;
   if (qore_ds_private::get(*priv->ds)->checkNotInObserver("rollback", xsink)) {
      // the statement and the connection stay as they are
      dba.cmd = DAH_NOCHANGE;
      return -1;
   }

   qore_ds_private* dsp = qore_ds_private::get(*priv->ds);
   // the values stay bound to the statement
   endResult();
   int rc = closeIntern(xsink, true);
   if (!dsp->isopen) {
      // the driver found that the connection is lost when it closed the statement: the transaction ended with it
      qore_thread_clear_failed_commit(dsp->identity);
      qore_thread_clear_lost_transaction(dsp->identity);
      return *xsink ? -1 : 0;
   }
   rc = dsp->rollbackIntern(xsink);
   //printd(5, "QoreSQLStatement::rollback() this: %p ds: %p rc: %d\n", this, priv->ds, rc);
   return rc;
}

int QoreSQLStatement::beginTransaction(ExceptionSink* xsink) {
   DBActionHelper dba(*this, xsink, DAH_ACQUIRE);
   if (!dba)
      return -1;
   if (qore_ds_private::get(*priv->ds)->checkNotInObserver("beginTransaction", xsink)) {
      // the statement and the connection stay as they are
      dba.cmd = DAH_NOCHANGE;
      return -1;
   }

   return priv->ds->beginTransaction(xsink);
}

QoreStringNode* QoreSQLStatement::getSQL(ExceptionSink* xsink) {
    // the action is needed for the lock that protects the SQL string, not for a connection: no connection is made
    DBActionHelper dba(*this, xsink, DAH_NOCHANGE, false);
    if (!dba && !dba.noConnection()) {
        return nullptr;
    }

    return str.empty() ? nullptr : new QoreStringNode(str);
}
