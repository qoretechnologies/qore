/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreFuture.h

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

#ifndef _QORE_INTERN_QOREFUTURE_H
#define _QORE_INTERN_QOREFUTURE_H

#include <qore/Qore.h>
#include <qore/QoreCondition.h>
#include <qore/QoreFuture.h>

#include <string>

//! Shared implementation for Future and Promise (internal only)
class qore_future_private : public QoreReferenceCounter {
public:
    enum State {
        PENDING,
        RESOLVED,
        REJECTED,
    };

    DLLLOCAL qore_future_private() : state(PENDING), waiting(0), future_retrieved(false) {
    }

    DLLLOCAL ~qore_future_private() {
        assert(state != PENDING || !waiting);
        ExceptionSink xsink;
        result.discard(&xsink);
        err_arg.discard(&xsink);
        if (future_obj) {
            future_obj->tDeref();
        }
    }

    //! Resolves the future with a value
    /** A value that is not stored is released after the lock: releasing a value can run Qore code (a destructor),
        and the lock is waited for by the private-data visitor of the value-aware registration checks, which must
        never wait for a lock that is held while Qore code runs (qore#6948)
    */
    DLLLOCAL void set(QoreValue val, ExceptionSink* xsink) {
        State old_state;
        {
            AutoLocker al(&lock);
            old_state = state;
            if (state == PENDING) {
                result = val;
                state = RESOLVED;
                cond.broadcast();
                return;
            }
        }
        val.discard(xsink);
        xsink->raiseException("PROMISE-ERROR", "Promise has already been %s",
            old_state == RESOLVED ? "resolved" : "rejected");
    }

    //! Rejects the future with an error
    DLLLOCAL void setError(const char* err, const char* desc, QoreValue arg, ExceptionSink* xsink);

    //! Resolves (\a err nullptr) or rejects the future, unless an object of \a objs was registered after the caller
    //! checked the value against it (qore#6948)
    /** The value-aware registration check marks an object before it reads its private data, with the values visitor
        of the class, which waits for the lock of this state: so if an object of \a objs that was not registered
        (\a was false) when the caller checked and marked the value is registered when the lock is held, the value is
        not stored, and the caller checks it again (the contract of qore_registered_object_mark_store()).

        @param val the result, or the error argument; released if not stored
        @param err the error code for a rejection, nullptr to resolve
        @param desc the error description for a rejection
        @param objs the objects that hand the state out (the Promise and its Future), nullptr entries are skipped
        @param was whether each object was registered when the caller checked the value
        @param n the number of objects
        @param xsink for the exception if the state is no longer pending

        @return 1 if the caller must check the value again (not stored), 0 otherwise (stored, or an exception raised)
    */
    DLLLOCAL int setGuarded(QoreValue val, const char* err, const char* desc, const QoreObject* const* objs,
            const bool* was, size_t n, ExceptionSink* xsink);

    //! Records the Future object that hands this state out (a transient reference), for the checks of the stores of
    //! the Promise into it (qore#6948)
    DLLLOCAL void setFutureObject(QoreObject* obj) {
        obj->tRef();
        QoreObject* old;
        {
            AutoLocker al(&lock);
            old = future_obj;
            future_obj = obj;
        }
        if (old) {
            old->tDeref();
        }
    }

    //! Returns the Future object that hands this state out with a transient reference, or nullptr
    DLLLOCAL QoreObject* getFutureObject() const {
        AutoLocker al(&lock);
        if (future_obj) {
            future_obj->tRef();
        }
        return future_obj;
    }

    //! Rejects the future by assimilating exceptions from an ExceptionSink
    DLLLOCAL void setException(ExceptionSink& xs);

    //! Gets the result (blocking)
    /** Returns the result value; on error, raises exception and returns nothing
        @param timeout_ms timeout in milliseconds; 0 = infinite
        @param xsink exception sink
        @return the result value
    */
    DLLLOCAL QoreValue get(int64 timeout_ms, ExceptionSink* xsink);

    //! Non-blocking check if the future is done (resolved or rejected)
    DLLLOCAL bool isDone() const {
        AutoLocker al(&lock);
        return state != PENDING;
    }

    //! Non-blocking check if the future was rejected
    DLLLOCAL bool isError() const {
        AutoLocker al(&lock);
        return state == REJECTED;
    }

    //! Cancels the future if still pending
    /** @return true if cancelled, false if already resolved/rejected
    */
    DLLLOCAL bool cancel() {
        AutoLocker al(&lock);
        if (state != PENDING) {
            return false;
        }
        err_code = "FUTURE-CANCELLED";
        err_desc = "Future was cancelled";
        state = REJECTED;
        cond.broadcast();
        return true;
    }

    //! Called from Promise destructor: reject if still pending
    DLLLOCAL void promiseDestroyed(ExceptionSink* xsink) {
        AutoLocker al(&lock);
        if (state == PENDING) {
            err_code = "PROMISE-ERROR";
            err_desc = "Promise destroyed without setting a value";
            state = REJECTED;
            cond.broadcast();
        }
    }

    //! Called from Future destructor: wake waiting threads with error
    DLLLOCAL void futureDestroyed(ExceptionSink* xsink) {
        AutoLocker al(&lock);
        if (waiting > 0) {
            xsink->raiseException("FUTURE-ERROR",
                "Future deleted while %d thread%s blocked on it",
                waiting, waiting == 1 ? " is" : "s are");
            err_code = "FUTURE-ERROR";
            err_desc = "Future deleted while thread(s) blocked on it";
            state = REJECTED;
            cond.broadcast();
        }
    }

    //! Mark that the future object has been retrieved
    DLLLOCAL bool markFutureRetrieved() {
        AutoLocker al(&lock);
        if (future_retrieved) {
            return false;
        }
        future_retrieved = true;
        return true;
    }

    DLLLOCAL void ref() {
        ROreference();
    }

    DLLLOCAL void deref() {
        if (ROdereference()) {
            delete this;
        }
    }

    //! Get the internal private data from a QorePromise object
    DLLLOCAL static qore_future_private* getFromPromise(QorePromise* p);

    //! Get the internal private data from a QoreFuture object
    DLLLOCAL static qore_future_private* getFromFuture(QoreFuture* f);

    //! Returns held Qore values (result and err_arg) for sandbox registration checks, or nullptr if rejected by
    //! sandboxed code or allocation fails (qore#6948)
    DLLLOCAL QoreListNode* getValuesForCheck() const;

private:
    mutable QoreThreadLock lock;
    QoreCondition cond;
    QoreValue result;
    std::string err_code;
    //! true if code that is sandboxed or acts for sandboxed code rejected the future: get() raises its error marked
    //! (qore#7139)
    bool err_sandboxed = false;
    //! the ID of the sandboxed Program of that code, or 0 if it is not known
    qore_program_id_t err_pgm_id = 0;
    std::string err_desc;
    QoreValue err_arg;
    State state;
    int waiting;
    bool future_retrieved;
    //! the Future object that hands this state out (a transient reference), or nullptr (qore#6948)
    QoreObject* future_obj = nullptr;
};

DLLLOCAL QoreListNode* qore_promise_check_values(AbstractPrivateData* pd);
DLLLOCAL QoreListNode* qore_future_check_values(AbstractPrivateData* pd);

#endif // _QORE_INTERN_QOREFUTURE_H
