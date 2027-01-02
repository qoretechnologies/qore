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

#ifndef _QORE_QORESQLSTATEMENT_H
#define _QORE_QORESQLSTATEMENT_H

#include "qore/intern/sql_statement_private.h"

#include "qore/intern/DatasourceStatementHelper.h"
#include "qore/intern/DbiForkRegistry.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/qore_dbi_private.h"

#include <algorithm>
#include <atomic>

#define STMT_IDLE      0
#define STMT_PREPARED  1
#define STMT_EXECED    2
#define STMT_DEFINED   3

// what the last bind of a statement failed to bind; see QoreSQLStatement::bind_failed
#define STMT_BIND_VALUES       (1 << 0)
#define STMT_BIND_PLACEHOLDERS (1 << 1)
#define STMT_BIND_ALL          (STMT_BIND_VALUES | STMT_BIND_PLACEHOLDERS)

class DBActionHelper;
class QoreColumnarResult;

class QoreSQLStatement : public AbstractPrivateData, public SQLStatement, public QoreDbiForkObject {
    friend class DBActionHelper;

protected:
    DLLLOCAL static const char* stmt_statuses[];

    // Datasource used to prepare the statement
    Datasource* stmtds = nullptr;
    // helper object for acquiring a Datasource pointer
    DatasourceStatementHelper* dsh;
    // copy of SQL string
    QoreString str;
    // copy of prepare args
    QoreListNode* prepare_args = nullptr;
    // the values bound to the statement with bind() or exec() (bind_args), bindPlaceholders() and bindValues()
    /** They are bound again whenever the driver's statement is prepared again: after a describe() that closed it (issue
        #6690), after the end of a transaction, also with another connection of a pool, and in a child process.  For
        placeholders the driver makes new output buffers.  bind() and exec() set every bind position, so they discard
        the values of the other two; close() and the preparation of another statement discard all of them
    */
    QoreListNode* bind_args = nullptr;
    QoreListNode* placeholder_args = nullptr;
    QoreListNode* value_args = nullptr;
    // STMT_BIND_* bits of the kinds whose last bind did not succeed as a whole
    /** The statement is not executed while a bit is set.  A bit is set before the driver is called, so that it is set
        however the bind ends, and it is cleared only by a successful bind of its kind (a bind of every position clears
        both), by the preparation of another statement and by close(); the end of a transaction, a lost connection and
        a describe() that closes the statement keep it
    */
    unsigned char bind_failed = 0;
    // if the statement has the output of an execution
    /** Set only by a successful execution, and for a statement that a driver creates for a result set; cleared before
        the driver is called to bind anything, to execute the statement or to prepare it, and when a lost connection
        frees the statement, while the status can stay STMT_EXECED
    */
    bool output_ready = false;
    // if a lost connection freed the result of the last execution, while the status stays as it is: nothing is read
    // from the driver until the statement is executed again
    bool result_lost = false;
    // if the result of the last execution ended with its transaction or with the start of an execution that failed, or
    // stayed in the parent of this process
    /** A method that only reads a result executes a statement that was prepared or bound and not executed yet; while
        this is set it raises an exception instead, as the statement would be executed a second time.  Cleared by a
        successful execution or bind, by the preparation of another statement and by close()
    */
    bool result_ended = false;
    // the largest numbers of values and of placeholders that the driver's prepared statement was given, also by a bind
    // that failed and by a bind of the kept values; see startExecution()
    size_t given_values = 0;
    size_t given_placeholders = 0;
    // if the driver's statement was given nothing but the kept values since it was prepared: preparing it again would
    // change nothing; see startExecution()
    bool rebound = false;
    // the lock of the datasource that the statement uses (sql_statement_private::ds)
    /** The datasource that the statement uses is what makes the statement a thread's (issue #2334): a statement of a
        DatasourcePool is used by the thread that holds that connection, and an action in another thread raises
        SQLSTATEMENT-ERROR, while a Datasource serializes the actions with its transaction lock.  The datasource is set
        and cleared, and read by an action of another thread, with this lock held; an action that uses no connection
        holds it while it reads the statement.  It is a leaf lock: no other lock is taken while it is held.
    */
    QoreThreadLock stmt_lock;
    // status; changed by the thread that uses the statement, and read by any thread with active(), so atomic
    std::atomic<unsigned char> status{STMT_IDLE};
    // raw prepare flag
    bool raw = false;
    // valid flag; changed by the thread that uses the statement, and read by any thread with valid(), so atomic
    std::atomic<bool> validp{false};
    //! the fork generation of the process that the driver data belongs to; see dropInheritedData()
    /** Set when the statement is prepared, by the thread that holds its connection, and when inherited data is
        dropped; read by every action of any thread, so atomic
    */
    std::atomic<unsigned> data_generation{0};

    DLLLOCAL int checkStatus(ExceptionSink* xsink, DBActionHelper& dba, int stat, const char* action);

    //! closes the statement; the values bound to it are discarded unless keep_values is set (issue #6690)
    DLLLOCAL int closeIntern(ExceptionSink* xsink, bool keep_values = false);
    //! called before the statement is closed with its transaction: its result, if it has one, ends
    DLLLOCAL void endResult() {
        if (status >= STMT_EXECED) {
            result_ended = true;
        }
    }
    //! discards the values bound to the statement (issue #6690)
    DLLLOCAL void discardBoundValues(ExceptionSink* xsink);
    //! keeps the values given to bind() or exec() as the values bound to every position (issue #6690)
    DLLLOCAL void storeBindArgs(const QoreListNode& l, ExceptionSink* xsink);
    //! gets the statement ready for a bind of every position
    /** If the driver's statement will be prepared again, the values bound before are discarded first: they are not
        bound again only to be replaced, and an error of one of them does not refuse the new ones.  The bind counts as
        failed from there on, so that the statement is not executed without values if it is not reached

        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int startBindAll(DBActionHelper& dba, const char* action, ExceptionSink* xsink);
    //! releases the values given to bind() or exec() once both kinds were bound after them: none of them is bound then
    DLLLOCAL void discardReplacedArgs(ExceptionSink* xsink);
    //! raises an exception and returns -1 if the last bind of the statement failed
    DLLLOCAL int checkBound(ExceptionSink* xsink) const;
    //! raises an exception and returns -1 if the statement was executed, but not successfully since its last bind
    DLLLOCAL int checkOutput(const char* action, ExceptionSink* xsink) const;
    //! calls the driver to bind values or placeholders
    /** @param kind the STMT_BIND_* bits of what the driver binds
        @param l the list that the driver binds
        @param bind the call of the driver, which returns 0 for success

        @return 0 for success, -1 if an exception was raised; the bits of \a kind are then set in bind_failed
    */
    template <typename B>
    DLLLOCAL int bindIntern(unsigned char kind, const QoreListNode& l, B bind, ExceptionSink* xsink) {
        bind_failed |= kind;
        output_ready = false;
        rebound = false;
        size_t& given = kind == STMT_BIND_PLACEHOLDERS ? given_placeholders : given_values;
        given = std::max(given, l.size());
        // an error counts also if the driver returns 0
        if (bind(*qore_dbi_private::get(*priv->ds->getDriver())) || *xsink) {
            return -1;
        }
        bind_failed &= ~kind;
        result_ended = false;
        return 0;
    }
    //! returns the number of values that the next execution gives the driver
    DLLLOCAL size_t getNumValues() const {
        const QoreListNode* l = value_args ? value_args : (bind_args ? bind_args : prepare_args);
        return l ? l->size() : 0;
    }
    //! prepares the driver's statement again if it was given more values or placeholders before than it has now
    /** A driver can bind only as many positions as there are values; the statement that is prepared again has nothing
        at the others.  What is bound now is bound to it again.

        The values given to prepare() count as well, so a statement prepared with more values than it is executed with
        is prepared twice after each result that was read: this costs time, and changes nothing else

        @return 0 for success, -1 if an exception was raised and the statement must not be executed
    */
    DLLLOCAL int startExecution(ExceptionSink* xsink);
    DLLLOCAL int execIntern(DBActionHelper& dba, ExceptionSink* xsink);
    DLLLOCAL int execDescribeIntern(DBActionHelper& dba, ExceptionSink* xsink);
    DLLLOCAL int defineIntern(ExceptionSink* xsink);
    DLLLOCAL int prepareIntern(ExceptionSink* xsink);
    //! returns true if values or placeholders are bound to the statement
    DLLLOCAL bool hasBoundValues() const {
        return bind_args || placeholder_args || value_args;
    }
    //! binds the values bound to the statement again to the driver's statement that was just prepared (issue #6690)
    DLLLOCAL int rebindIntern(ExceptionSink* xsink);
    DLLLOCAL int prepareArgs(bool n_raw, const QoreString& n_str, const QoreListNode* args, ExceptionSink* xsink);

public:
    DLLLOCAL QoreSQLStatement(DatasourceStatementHelper* dsh) : dsh(dsh->helperRefSelf()),
            data_generation(qore_fork_get_generation()) {
        forkRegister();
    }

    DLLLOCAL QoreSQLStatement(Datasource* ds, void* data, DatasourceStatementHelper* dsh, unsigned char status);

    DLLLOCAL ~QoreSQLStatement();

    using AbstractPrivateData::deref;
    DLLLOCAL virtual void deref(ExceptionSink* xsink);

    DLLLOCAL int prepare(const QoreString& n_str, const QoreListNode* args, ExceptionSink* xsink);

    DLLLOCAL int prepareRaw(const QoreString& n_str, ExceptionSink* xsink);

    DLLLOCAL int bind(const QoreListNode& l, ExceptionSink* xsink);
    DLLLOCAL int bindPlaceholders(const QoreListNode& l, ExceptionSink* xsink);
    DLLLOCAL int bindValues(const QoreListNode& l, ExceptionSink* xsink);

    DLLLOCAL int exec(const QoreListNode* args, ExceptionSink* xsink);

    DLLLOCAL int affectedRows(ExceptionSink* xsink);

    DLLLOCAL QoreHashNode* getOutput(ExceptionSink* xsink);

    DLLLOCAL QoreHashNode* getOutputRows(ExceptionSink* xsink);

    DLLLOCAL bool next(ExceptionSink* xsink);
    DLLLOCAL bool valid();

    DLLLOCAL int define(ExceptionSink* xsink);

    DLLLOCAL QoreHashNode* fetchRow(ExceptionSink* xsink);

    DLLLOCAL QoreListNode* fetchRows(int rows, ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* fetchColumns(int rows, ExceptionSink* xsink);
    DLLLOCAL QoreColumnarResult* fetchColumnar(int rows, ExceptionSink* xsink);

    DLLLOCAL QoreHashNode* describe(ExceptionSink* xsink);

    DLLLOCAL int close(ExceptionSink* xsink);
    DLLLOCAL int commit(ExceptionSink* xsink);
    DLLLOCAL int rollback(ExceptionSink* xsink);
    DLLLOCAL int beginTransaction(ExceptionSink* xsink);

    DLLLOCAL bool active() const;
    DLLLOCAL bool currentThreadInTransaction(ExceptionSink* xsink);

    // called by the datasource object if the connection is lost or the transaction has been committed or rolled back
    DLLLOCAL void transactionDone(bool clear, bool close, ExceptionSink* xsink);

    //! gives up driver data that belongs to a connection of an ancestor process, in a child created with fork()
    /** The data belongs to the connection that the statement was prepared on, which this process gave up without
        calling the driver (see qore_ds_private::abandon()): it is given up the same way, the statement leaves that
        connection, and it is prepared again on its next use

        @return true if the data was given up
    */
    DLLLOCAL bool dropInheritedData();

    //! initializes the statement's lock again in a child process created with fork(); see QoreDbiForkObject
    DLLLOCAL virtual void forkChild() noexcept {
        stmt_lock.reinitAfterFork();
    }

    DLLLOCAL QoreStringNode* getSQL(ExceptionSink* xsink);
};

#endif
