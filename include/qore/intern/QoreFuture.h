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
#include "qore/intern/QoreSandboxMemory.h"

#include <memory>
#include <string>

class HttpClientProgressWait;
struct HttpClientProgress;

//! The code and the description of the error that rejects a future (qore#9945)
/** Text is given as C strings; if either is not a string, both are given as values, which are stored and raised as they
    are, as the values of a throw statement can have any type.  Everything here belongs to the caller
*/
struct QoreFutureRejection {
    const char* err = "";
    const char* desc = "";
    QoreValue err_val;
    QoreValue desc_val;
    //! true if the values are used, false if the text is
    bool values = false;

    DLLLOCAL QoreFutureRejection(const char* err, const char* desc) : err(err), desc(desc) {
    }

    DLLLOCAL QoreFutureRejection(QoreValue err, QoreValue desc) : err_val(err), desc_val(desc), values(true) {
    }
};

//! The values of a store in a future that a registered object checks: those that are nodes (qore#6948, qore#9945)
struct QoreFutureStoreValues {
    QoreValue v[3];
    unsigned n = 0;

    //! \a rej can be nullptr
    DLLLOCAL QoreFutureStoreValues(const QoreValue& val, const QoreFutureRejection* rej) {
        add(val);
        if (rej && rej->values) {
            add(rej->err_val);
            add(rej->desc_val);
        }
    }

    DLLLOCAL void add(const QoreValue& val) {
        if (val.hasNode()) {
            v[n++] = val;
        }
    }
};

//! Shared implementation for Future and Promise (internal only)
class qore_future_private : public QoreReferenceCounter {
public:
    //! The private data of a Future object: wakes the waiting threads also if the destructor of the object is not run
    /** QoreFuture is a type of the public API and keeps its layout; see AbstractDestructorPrivateData
    */
    class ObjectFuture final : public QoreFuture, public AbstractDestructorPrivateData {
    public:
        DLLLOCAL explicit ObjectFuture(qore_future_private* p) : QoreFuture(p) {
        }

        DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
            destructor(xsink);
        }
    };

    enum State {
        PENDING,
        RESOLVED,
        REJECTED,
    };

    DLLLOCAL qore_future_private() : state(PENDING), waiting(0), future_retrieved(false), future_destroyed(false) {
    }

    DLLLOCAL ~qore_future_private() {
        assert(state != PENDING || !waiting);
        ExceptionSink xsink;
        result.discard(&xsink);
        err_arg.discard(&xsink);
        err_code_val.discard(&xsink);
        err_desc_val.discard(&xsink);
        if (future_obj) {
            future_obj->tDeref();
        }
        if (promise_obj) {
            promise_obj->tDeref();
        }
    }

    //! Resolves the future with a value
    /** The value is checked and marked for the Promise and the Future objects that hand the state out when a
        process-wide registration accepted either (see storeChecked()); a value that they refuse rejects the future
        with the refusal (\c SANDBOX-REGISTRATION-ERROR) instead, as the writer can be code in the background, which
        cannot make the store again (qore#6948).

        A value that is not stored is released after the lock: releasing a value can run Qore code (a destructor),
        and the lock is waited for by the private-data visitor of the value-aware registration checks, which must
        never wait for a lock that is held while Qore code runs (qore#6948)

        @throw PROMISE-ERROR the state is no longer pending
    */
    DLLLOCAL void set(QoreValue val, ExceptionSink* xsink) {
        qore_sb_adopt_put(sb_owner.get(), val);
        storeChecked(val, nullptr, false, xsink);
    }

    //! Rejects the future with an error; the argument is checked as the value of set() is
    /** @param host_origin true if trusted code gives the text (qore_running_code_is_trusted()), whose paths of the host
        code restricted from external information gets by their file names (qore#9181)
    */
    DLLLOCAL void setError(const char* err, const char* desc, QoreValue arg, bool host_origin, ExceptionSink* xsink) {
        qore_sb_adopt_put(sb_owner.get(), arg);
        QoreFutureRejection rej(err, desc);
        storeChecked(arg, &rej, host_origin, xsink);
    }

    //! Resolves (\a rej nullptr) or rejects the future with a value checked and marked for the Promise and the
    //! Future objects that hand the state out, either of which a process-wide registration can have accepted
    //! (qore#6948)
    /** Every writer of the state stores through here, setException() or setGuarded(), so that a value that reaches
        the readers of a registered Promise or Future is checked whoever writes it: Promise::set() and
        Promise::setError(), and the code of the library and of the modules that resolves a state in the background
        (call_async(), the HTTP client connections, the poll pipelines, the completion actions).  A value that the
        check refuses is not stored: the future is rejected with the refusal (\c SANDBOX-REGISTRATION-ERROR, not
        raised in \a xsink), so that it never stays pending.

        @param val the result, or the error argument; stored or released
        @param rej the error for a rejection, nullptr to resolve
        @param host_origin true if trusted code gives the text of a rejection (qore#9181)
        @param xsink for the exception if the state is no longer pending
    */
    DLLLOCAL void storeChecked(QoreValue val, const QoreFutureRejection* rej, bool host_origin, ExceptionSink* xsink);

    //! Resolves (\a rej nullptr) or rejects the future, unless an object of \a objs was registered after the caller
    //! checked the value against it (qore#6948)
    /** The value-aware registration check marks an object before it reads its private data, with the values visitor
        of the class, which waits for the lock of this state: so if an object of \a objs that was not registered
        (\a was false) when the caller checked and marked the value is registered when the lock is held, the value is
        not stored, and the caller checks it again (the contract of qore_registered_object_mark_store()).

        @param val the result, or the error argument; released if not stored
        @param rej the error for a rejection, nullptr to resolve; its values are referenced if they are stored
        @param host_origin true if trusted code gives the text of a rejection (qore#9181)
        @param objs the objects that hand the state out (the Promise and its Future), nullptr entries are skipped
        @param was whether each object was registered when the caller checked the value
        @param n the number of objects
        @param xsink for the exception if the state is no longer pending

        @return 1 if the caller must check the value again (not stored), 0 otherwise (stored, or an exception raised)
    */
    DLLLOCAL int setGuarded(QoreValue val, const QoreFutureRejection* rej, bool host_origin,
            const QoreObject* const* objs, const bool* was, size_t n, ExceptionSink* xsink);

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

    //! Records the Promise object whose private data holds this state (a transient reference), for the checks of the
    //! stores of the code that resolves it in the background (qore#6948)
    DLLLOCAL void setPromiseObject(QoreObject* obj) {
        obj->tRef();
        AutoLocker al(&lock);
        assert(!promise_obj);
        promise_obj = obj;
    }

    //! Returns the Promise object (\a objs[0]) and the Future object (\a objs[1]) that hand this state out, each with
    //! a transient reference or nullptr (qore#6948)
    DLLLOCAL void getGuardObjects(QoreObject* objs[2]) const {
        AutoLocker al(&lock);
        objs[0] = promise_obj;
        objs[1] = future_obj;
        for (unsigned i = 0; i < 2; ++i) {
            if (objs[i]) {
                objs[i]->tRef();
            }
        }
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

    //! Gets the response of an HTTP request with a limit on the time in which none of its data is sent or received
    /** @param pw the wait with the limit
        @param limit_ms the limit in milliseconds for the description of the \c FUTURE-TIMEOUT exception
        @param xsink exception sink
        @return the result value
    */
    DLLLOCAL QoreValue get(HttpClientProgressWait& pw, int64 limit_ms, ExceptionSink* xsink);

    //! Sets the record of the data of the HTTP request that this state is the response of
    /** Called before the request is submitted, and so before another thread has the state */
    DLLLOCAL void setHttpProgress(std::shared_ptr<HttpClientProgress> p) {
        http_progress = std::move(p);
    }

    //! Returns the record set with setHttpProgress(), if any
    DLLLOCAL const std::shared_ptr<HttpClientProgress>& getHttpProgress() const {
        return http_progress;
    }

    //! Returns the result or raises the error of a state that is no longer pending; called with the lock held
    DLLLOCAL QoreValue getResultLocked(ExceptionSink* xsink);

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

    //! Called from Future destructor: wake waiting threads with error; a later call of get() does not wait
    DLLLOCAL void futureDestroyed(ExceptionSink* xsink) {
        AutoLocker al(&lock);
        // a second call finds nothing left to do
        if (future_destroyed) {
            return;
        }
        future_destroyed = true;
        // a thread that waits gets a result that is there already, also if it has not run since
        if (waiting > 0 && state == PENDING) {
            xsink->raiseException("FUTURE-ERROR",
                "Future deleted while %d thread%s blocked on it",
                waiting, waiting == 1 ? " is" : "s are");
            err_code = "FUTURE-ERROR";
            err_desc = "Future deleted while thread(s) blocked on it";
            state = REJECTED;
            cond.broadcast();
        }
    }

#ifdef DEBUG
    //! Counts \a n waiting threads, as a thread that was woken and has not run yet still is; for tests
    DLLLOCAL void dbgCountWaiter(int n) {
        AutoLocker al(&lock);
        waiting += n;
    }
#endif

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

    //! Returns held Qore values (the result, or the values of the error) for sandbox registration checks, or nullptr if rejected by
    //! sandboxed code or allocation fails (qore#6948)
    DLLLOCAL QoreListNode* getValuesForCheck() const;

private:
    //! charged to the sandbox call that created the Promise (qore#10483); destroyed last
    QoreSandboxContainerCharge sb_owner{sizeof(qore_future_private)};
    mutable QoreThreadLock lock;
    QoreCondition cond;
    QoreValue result;
    std::string err_code;
    //! true if code that is sandboxed or acts for sandboxed code rejected the future: get() raises its error marked
    //! (qore#7139)
    bool err_sandboxed = false;
    //! the ID of the sandboxed Program of that code, or 0 if it is not known
    qore_program_id_t err_pgm_id = 0;
    //! true if trusted code chose the text of the error: get() raises it with that origin (qore#9181)
    bool err_host_origin = false;
    std::string err_desc;
    //! the code and the description of the error if one of them is not text (err_values; qore#9945)
    QoreValue err_code_val;
    QoreValue err_desc_val;
    //! true if get() raises err_code_val and err_desc_val instead of the text
    bool err_values = false;
    QoreValue err_arg;
    State state;
    int waiting;
    //! the record of the data of the HTTP request that this state is the response of, if it is one
    std::shared_ptr<HttpClientProgress> http_progress;
    bool future_retrieved;
    //! the Future object was deleted; see futureDestroyed()
    bool future_destroyed;
    //! the Future object that hands this state out (a transient reference), or nullptr (qore#6948)
    QoreObject* future_obj = nullptr;
    //! the Promise object whose private data holds this state (a transient reference), or nullptr (qore#6948)
    QoreObject* promise_obj = nullptr;

};

DLLLOCAL QoreListNode* qore_promise_check_values(AbstractPrivateData* pd);
DLLLOCAL QoreListNode* qore_future_check_values(AbstractPrivateData* pd);

#endif // _QORE_INTERN_QOREFUTURE_H
