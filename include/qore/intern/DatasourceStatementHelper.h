/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  DatasourceStatementHelper.h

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

#ifndef _QORE_DATASOURCESTATEMENTHELPER_H
#define _QORE_DATASOURCESTATEMENTHELPER_H

class QoreSQLStatement;

class DatasourceStatementHelper {
public:
    DLLLOCAL DatasourceStatementHelper() {}
    DLLLOCAL virtual ~DatasourceStatementHelper() {}

    DLLLOCAL Datasource* helperStartAction(ExceptionSink* xsink, bool& new_transaction) {
        return helperStartActionImpl(xsink, new_transaction);
    }

    //! starts an action with the connection the statement can use without making one
    /** A closed datasource is not opened, but its transaction lock is taken as for any other action; a pool does
        not give the thread a connection if it holds none.  If there is no connection to use, \a connected is set to
        false with no exception raised, and the action must be ended with helperEndActionNoConnect().

        @param connected set to false if there is no connection to use; not changed otherwise

        @return the datasource for the action: if \a connected is false, the closed datasource whose transaction lock
        is held, or nullptr for a pool; nullptr if an exception was raised
    */
    DLLLOCAL Datasource* helperStartActionNoConnect(ExceptionSink* xsink, bool& new_transaction, bool& connected) {
        return helperStartActionNoConnectImpl(xsink, new_transaction, connected);
    }

    //! ends an action started with helperStartActionNoConnect() that had no connection to use
    /** releases the transaction lock of a closed datasource if the action acquired it
    */
    DLLLOCAL void helperEndActionNoConnect(bool new_transaction) {
        helperEndActionNoConnectImpl(new_transaction);
    }

    DLLLOCAL void helperDestructor(QoreSQLStatement* s, ExceptionSink* xsink) {
        helperDestructorImpl(s, xsink);
    }

    //! A newly acquired connection with no statement or transaction to finish is released without a commit.
    DLLLOCAL Datasource* helperEndAction(char cmd, bool new_transaction, ExceptionSink* xsink, bool not_started = false) {
        return helperEndActionImpl(cmd, new_transaction, xsink, not_started);
    }

    DLLLOCAL DatasourceStatementHelper* helperRefSelf() {
        return helperRefSelfImpl();
    }

    //! returns true if the calls of the current thread are refused because its transaction was lost
    DLLLOCAL bool helperHasLostTransaction() {
        return helperHasLostTransactionImpl();
    }

    //! returns true if a commit or rollback ends a lost transaction of this thread without using a connection
    DLLLOCAL bool helperEndsLostTransaction() {
        return helperEndsLostTransactionImpl();
    }

    //! returns the identity of the datasource or pool; see qore_ds_identity_t
    DLLLOCAL const std::shared_ptr<const char>& helperGetIdentity() const {
        return helperGetIdentityImpl();
    }

    //! returns true if the current thread holds the connection \a ds
    /** \a ds is the connection that a statement uses: a connection of a DatasourcePool, or the Datasource, whose
        connection the thread holding its transaction lock uses
    */
    DLLLOCAL bool helperHeldByCurrentThread(Datasource* ds) {
        return helperHeldByCurrentThreadImpl(ds);
    }

    //! returns true if the current thread holds the lock that the connection values in use are changed with
    /** For assertions: a ManagedDatasource changes them with its \c ds_lock held, which a thread that does not hold
        its connection takes to read them (qore#6142); the connections of a pool are changed only by the thread that
        holds them
    */
    DLLLOCAL bool helperHoldsConnectionValuesLock() const {
        return helperHoldsConnectionValuesLockImpl();
    }

    //! see helperHoldsConnectionValuesLock(); a debug build of a ManagedDatasource checks that it holds \c ds_lock
    DLLLOCAL virtual bool helperHoldsConnectionValuesLockImpl() const {
        return true;
    }

    // must dereference the datasource-providing object
    virtual void helperDestructorImpl(QoreSQLStatement* s, ExceptionSink* xsink) = 0;
    virtual Datasource* helperStartActionImpl(ExceptionSink* xsink, bool& new_transaction) = 0;
    virtual Datasource* helperStartActionNoConnectImpl(ExceptionSink* xsink, bool& new_transaction,
        bool& connected) = 0;
    virtual void helperEndActionNoConnectImpl(bool new_transaction) = 0;
    virtual Datasource* helperEndActionImpl(char cmd, bool new_transaction, ExceptionSink* xsink,
        bool not_started) = 0;
    virtual DatasourceStatementHelper* helperRefSelfImpl() = 0;
    virtual bool helperHeldByCurrentThreadImpl(Datasource* ds) = 0;
    virtual bool helperHasLostTransactionImpl() = 0;
    virtual bool helperEndsLostTransactionImpl() = 0;
    virtual const std::shared_ptr<const char>& helperGetIdentityImpl() const = 0;
};

#endif
