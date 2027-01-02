/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreFuture.cpp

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

#include <qore/Qore.h>
#include "qore/intern/QoreFuture.h"
#include "qore/intern/HttpClientProgress.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreObjectIntern.h"

#include <mutex>

// --- QoreFuture ---

QoreFuture::QoreFuture(qore_future_private* p) : priv(p) {
    priv->ref();
}

QoreFuture::~QoreFuture() {
}

namespace {
//! releases the transient references of the guard objects of a state
struct QoreFutureGuardObjects {
    QoreObject* objs[2] = {nullptr, nullptr};

    ~QoreFutureGuardObjects() {
        for (QoreObject* o : objs) {
            if (o) {
                o->tDeref();
            }
        }
    }

    //! checks and marks the values for each object; returns -1 with the refusal raised in \a xs if refused (qore#6948)
    int check(const QoreFutureStoreValues& vals, bool* was, const char* what, ExceptionSink& xs) const {
        for (unsigned i = 0; i < 2; ++i) {
            was[i] = objs[i] && qore_object_is_registered(objs[i]);
            if (objs[i] && vals.n && qore_registered_object_store(objs[i], QRCK_DATA, vals.v, vals.n, what, &xs)) {
                return -1;
            }
        }
        return 0;
    }

    //! returns true if an object that was not registered when the value was checked is registered now
    bool registeredMeanwhile(const bool* was) const {
        for (unsigned i = 0; i < 2; ++i) {
            if (objs[i] && !was[i] && qore_object_is_registered(objs[i])) {
                return true;
            }
        }
        return false;
    }
};
}

void qore_future_private::storeChecked(QoreValue val, const QoreFutureRejection* rej, bool host_origin,
        ExceptionSink* xsink) {
    QoreFutureGuardObjects g;
    getGuardObjects(g.objs);
    const QoreObject* objs[2] = {g.objs[0], g.objs[1]};
    const QoreFutureStoreValues vals(val, rej);
    while (true) {
        bool was[2];
        ExceptionSink refusal;
        if (g.check(vals, was, rej ? "reject" : "resolve", refusal)) {
            // the value is not stored: the future is rejected with the refusal, as a writer in the background cannot
            // make the store again, and the state would otherwise stay pending
            val.discard(xsink);
            setException(refusal);
            return;
        }
        if (!setGuarded(val.refSelf(), rej, host_origin, objs, was, 2, xsink)) {
            val.discard(xsink);
            return;
        }
        // an object was registered after the check: the value is checked again
    }
}

#ifdef DEBUG
// the code that the next store of a Promise of the thread runs before it sets the state (tests, qore#6948)
DLLLOCAL constinit thread_local ResolvedCallReferenceNode* qore_dbg_promise_store_hook = nullptr;

namespace {
//! releases a hook that the thread set and no store used when the thread ends (qore#6948)
void qore_dbg_release_promise_store_hook(void*) {
    qore_dbg_set_promise_store_hook(nullptr);
}
}

void qore_dbg_set_promise_store_hook(ResolvedCallReferenceNode* hook) {
    // registered once, when a test sets a hook first
    static std::once_flag cleanup_once;
    if (hook) {
        std::call_once(cleanup_once, [] () {
            tclist.push(qore_dbg_release_promise_store_hook, nullptr);
        });
    }
    if (qore_dbg_promise_store_hook) {
        ExceptionSink xsink;
        qore_dbg_promise_store_hook->deref(&xsink);
        xsink.clear();
    }
    qore_dbg_promise_store_hook = hook;
}
#endif

int qore_future_private::setGuarded(QoreValue val, const QoreFutureRejection* rej, bool host_origin,
        const QoreObject* const* objs, const bool* was, size_t n, ExceptionSink* xsink) {
    // as in setError(), not under the lock
    qore_program_id_t n_err_pgm_id = 0;
    const bool n_err_sandboxed = rej ? qore_code_origin_sandboxed(&n_err_pgm_id) : false;
    State old_state;
    {
        AutoLocker al(&lock);
        for (size_t i = 0; i < n; ++i) {
            if (objs[i] && !was[i] && qore_object_is_registered(objs[i])) {
                old_state = PENDING;
                goto retry;
            }
        }
        old_state = state;
        if (state == PENDING) {
            if (rej) {
                if (rej->values) {
                    err_code_val = rej->err_val.refSelf();
                    err_desc_val = rej->desc_val.refSelf();
                    err_values = true;
                } else {
                    err_code = rej->err;
                    err_desc = rej->desc;
                }
                err_arg = val;
                err_sandboxed = n_err_sandboxed;
                err_pgm_id = n_err_pgm_id;
                err_host_origin = host_origin;
                state = REJECTED;
            } else {
                result = val;
                state = RESOLVED;
            }
            cond.broadcast();
            return 0;
        }
    }
    // the value that is not stored is released after the lock (see set())
    val.discard(xsink);
    xsink->raiseException("PROMISE-ERROR", "Promise has already been %s",
        old_state == RESOLVED ? "resolved" : "rejected");
    return 0;
retry:
    val.discard(xsink);
    return *xsink ? 0 : 1;
}

void qore_future_private::setException(ExceptionSink& xs) {
    // the exception is read and released without the lock, which only stores the values: releasing a value can run
    // Qore code (a destructor), and the lock is waited for by the private-data visitor of the value-aware registration
    // checks, which must never wait for a lock that is held while Qore code runs (qore#6948)
    qore_program_id_t n_err_pgm_id = 0;
    // the exception of code that is sandboxed or acts for sandboxed code is raised marked by get() (qore#7139)
    bool n_err_sandboxed = qore_exception_sandboxed_origin(xs, n_err_pgm_id);
    // the text is stored as it was raised and scrubbed for the code that receives it from get() (qore#9181)
    bool n_err_host_origin = qore_exception_host_origin(xs);
    std::string n_err_code, n_err_desc;
    // a code or a description that is not text: both are stored as they are (qore#9945)
    bool n_err_values = false;
    QoreValue n_err_code_val, n_err_desc_val;
    QoreValue n_err_arg;
    auto release_values = [&] () {
        ExceptionSink discard_xsink;
        for (QoreValue* v : {&n_err_arg, &n_err_code_val, &n_err_desc_val}) {
            v->discard(&discard_xsink);
            v->clear();
        }
        discard_xsink.clear();
    };
    // Store the exception info from the sink
    auto read_exception = [&] (ExceptionSink& sink) {
        QoreHashNode* ex = qore_exception_take_raw_info(sink);
        if (ex) {
            QoreValue errv = ex->getKeyValue("err");
            QoreValue descv = ex->getKeyValue("desc");
            QoreValue argv = ex->getKeyValue("arg");
            n_err_values = errv.getType() != NT_STRING || descv.getType() != NT_STRING;
            if (n_err_values) {
                n_err_code_val = errv.refSelf();
                n_err_desc_val = descv.refSelf();
            } else {
                QoreStringValueHelper err(errv);
                n_err_code = err->c_str();
                QoreStringValueHelper desc(descv);
                n_err_desc = desc->c_str();
            }
            n_err_arg = argv.refSelf();
            ex->deref(nullptr);
        }
    };
    read_exception(xs);
    // the values are handed out by get() as the result is: they are checked and marked for the Promise and the Future
    // objects that hand the state out, either of which a process-wide registration can have accepted (qore#6948)
    QoreFutureGuardObjects g;
    getGuardObjects(g.objs);
    while (true) {
        bool was[2];
        ExceptionSink refusal;
        QoreFutureRejection rej(n_err_code_val, n_err_desc_val);
        if (g.check(QoreFutureStoreValues(n_err_arg, &rej), was, "reject", refusal)) {
            // the refusal is stored in place of the exception: it has no argument
            release_values();
            n_err_values = false;
            n_err_sandboxed = false;
            n_err_pgm_id = 0;
            n_err_host_origin = qore_exception_host_origin(refusal);
            read_exception(refusal);
            refusal.clear();
            n_err_arg.discard(&refusal);
            n_err_arg.clear();
            refusal.clear();
        }
        {
            AutoLocker al(&lock);
            // registered after the check: the values are checked again (see setGuarded())
            if ((n_err_arg || n_err_values) && g.registeredMeanwhile(was)) {
                continue;
            }
            if (state == PENDING) {
                err_sandboxed = n_err_sandboxed;
                err_pgm_id = n_err_pgm_id;
                err_host_origin = n_err_host_origin;
                err_code = std::move(n_err_code);
                err_desc = std::move(n_err_desc);
                err_values = n_err_values;
                err_code_val = n_err_code_val;
                n_err_code_val.clear();
                err_desc_val = n_err_desc_val;
                n_err_desc_val.clear();
                err_arg = n_err_arg;
                n_err_arg.clear();
                state = REJECTED;
                cond.broadcast();
            }
        }
        break;
    }
    // values that were not stored and the exception are released after the lock
    release_values();
    xs.clear();
}

QoreValue qore_future_private::get(int64 timeout_ms, ExceptionSink* xsink) {
    // The timeout is a wall-clock deadline, not a per-wait window.
    //
    // Earlier versions passed `timeout_ms` directly to waitWithInterrupt
    // on every loop iteration.  If the cond fired (signal OR pthread
    // spurious wake) but state was still PENDING, the loop re-entered
    // the wait with the FULL ORIGINAL timeout — restarting the
    // countdown.  Empirically this caused HTTPCLIENT-TIMEOUT failures
    // observed during a timeout test (120s request_timeout failed to
    // fire; thread parked in FutureImpl::get() for 30+ minutes against
    // slow-streaming LLM endpoints).  Compute an absolute deadline in
    // microseconds and recompute `remaining` per iteration so the
    // timeout fires at the intended time regardless of spurious wakes.
    //
    // Use a monotonic clock for both the deadline and the per-iteration `now_us` below so the
    // timeout measures true elapsed (physical) time and cannot be shortened or extended by
    // wall-clock (CLOCK_REALTIME) steps from NTP / host time adjustments.  QoreCondition's timed
    // wait is likewise monotonic, so the relative cond_timeout_ms maps to the same physical
    // interval.  Mirrors the deadline pattern in
    // include/qore/AbstractHttpPollConnection.h:109-111.
    const bool has_deadline = (timeout_ms > 0);
    int64 deadline_us = 0;
    if (has_deadline) {
        deadline_us = q_clock_getmicros_monotonic() + timeout_ms * 1000LL;
    }

    AutoLocker al(&lock);
    ++waiting;
    while (state == PENDING) {
        // the object was deleted before this thread was counted: nothing would wake it
        if (future_destroyed) {
            --waiting;
            xsink->raiseException("FUTURE-ERROR", "Future has been deleted in another thread");
            return QoreValue();
        }
        int64 cond_timeout_ms;
        if (has_deadline) {
            int64 now_us = q_clock_getmicros_monotonic();
            int64 remaining_us = deadline_us - now_us;
            if (remaining_us <= 0) {
                --waiting;
                xsink->raiseException("FUTURE-TIMEOUT",
                    "timed out after " QLLD "ms waiting for future result",
                    timeout_ms);
                return QoreValue();
            }
            // Round up sub-millisecond remainder so we never pass 0
            // (which waitWithInterrupt treats as poll-don't-wait at
            // some sites; here ms < 0 means infinite, but 0 would be
            // a no-wait that consumes CPU until the deadline).
            cond_timeout_ms = (remaining_us + 999) / 1000;
        } else {
            cond_timeout_ms = -1;  // infinite
        }
        int rc = cond.waitWithInterrupt(&lock, cond_timeout_ms, xsink);
        if (rc == QORE_COND_RESULT_INTERRUPTED) {
            --waiting;
            return QoreValue();
        }
        if (state != PENDING) {
            break;
        }
        if (rc == QORE_COND_RESULT_TIMEOUT) {
            --waiting;
            xsink->raiseException("FUTURE-TIMEOUT",
                "timed out after " QLLD "ms waiting for future result", timeout_ms);
            return QoreValue();
        }
        // Spurious wake or unrelated broadcast: the loop re-enters
        // waitWithInterrupt with a freshly-computed `remaining` so the
        // overall wait still respects the wall-clock deadline.
    }
    --waiting;
    return getResultLocked(xsink);
}

QoreValue qore_future_private::get(HttpClientProgressWait& pw, int64 limit_ms, ExceptionSink* xsink) {
    AutoLocker al(&lock);
    int rc;
    {
        // the wait can throw std::bad_alloc
        struct WaitingHelper {
            int& waiting;

            explicit WaitingHelper(int& waiting) : waiting(waiting) {
                ++waiting;
            }

            ~WaitingHelper() {
                --waiting;
            }
        } wh(waiting);
        rc = pw.wait(lock, cond, xsink, [this]() { return state != PENDING; });
    }
    if (rc == QORE_COND_RESULT_INTERRUPTED) {
        return QoreValue();
    }
    if (state == PENDING) {
        xsink->raiseException("FUTURE-TIMEOUT", "timed out after " QLLD "ms in which no data was sent or received",
            limit_ms);
        return QoreValue();
    }
    return getResultLocked(xsink);
}

QoreValue qore_future_private::getResultLocked(ExceptionSink* xsink) {
    if (state == REJECTED) {
        if (err_values) {
            // as they were given, which can be with any type, as in a throw statement (qore#9945)
            qore_raise_exception_values(*xsink, err_code_val.refSelf(), err_desc_val.refSelf(), err_arg.refSelf());
        } else {
            xsink->raiseExceptionArg(err_code.c_str(), err_arg.refSelf(), "%s", err_desc.c_str());
        }
        // text that sandboxed code chose is reported marked, whoever gets the result (qore#7139)
        if (err_sandboxed) {
            qore_mark_last_exception_sandboxed(*xsink, err_pgm_id);
        }
        // the paths of the host in the text of trusted code are scrubbed for restricted code that gets it (qore#9181)
        qore_set_last_exception_host_origin(*xsink, err_host_origin);
        return QoreValue();
    }

    assert(state == RESOLVED);
    return result.refSelf();
}

QoreValue QoreFuture::get(int64 timeout_ms, ExceptionSink* xsink) {
    return priv->get(timeout_ms, xsink);
}

bool QoreFuture::isDone() const {
    return priv->isDone();
}

bool QoreFuture::isError() const {
    return priv->isError();
}

bool QoreFuture::cancel() {
    return priv->cancel();
}

void QoreFuture::destructor(ExceptionSink* xsink) {
    priv->futureDestroyed(xsink);
}

void QoreFuture::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        priv->deref();
        delete this;
    }
}

// --- QorePromise ---

QorePromise::QorePromise() : priv(new qore_future_private()) {
}

QorePromise::~QorePromise() {
}

void QorePromise::set(QoreValue val, ExceptionSink* xsink) {
    priv->set(val, xsink);
}

void QorePromise::setError(const char* err, const char* desc, QoreValue arg, ExceptionSink* xsink) {
    // the text of the C++ code that calls this function, such as the errors of a request that the async I/O controller
    // gives on its own thread: not the text of trusted Qore code (qore#9181)
    priv->setError(err, desc, arg, false, xsink);
}

void QorePromise::setException(ExceptionSink& xs) {
    priv->setException(xs);
}

QoreFuture* QorePromise::getFuture(ExceptionSink* xsink) {
    if (!priv->markFutureRetrieved()) {
        xsink->raiseException("PROMISE-ERROR", "Future has already been retrieved from this Promise");
        return nullptr;
    }
    return new qore_future_private::ObjectFuture(priv);
}

void QorePromise::destructor(ExceptionSink* xsink) {
    priv->promiseDestroyed(xsink);
}

void QorePromise::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        priv->deref();
        delete this;
    }
}

qore_future_private* qore_future_private::getFromPromise(QorePromise* p) {
    return p->priv;
}

qore_future_private* qore_future_private::getFromFuture(QoreFuture* f) {
    return f->priv;
}

QoreListNode* qore_future_private::getValuesForCheck() const {
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    // Leaf lock, never held across user callbacks; wait on it so concurrent set()/get() does not spuriously refuse.
    AutoLocker al(lock);
    if (err_sandboxed) {
        return nullptr;
    }
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), &xs);
        if (result) {
            rv->push(result.refSelf(), nullptr);
        }
        for (const QoreValue* v : {&err_arg, &err_code_val, &err_desc_val}) {
            if (*v) {
                rv->push(v->refSelf(), nullptr);
            }
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_promise_check_values(AbstractPrivateData* pd) {
    qore_future_private* p = qore_future_private::getFromPromise(static_cast<QorePromise*>(pd));
    return p ? p->getValuesForCheck() : nullptr;
}

QoreListNode* qore_future_check_values(AbstractPrivateData* pd) {
    qore_future_private* p = qore_future_private::getFromFuture(static_cast<QoreFuture*>(pd));
    return p ? p->getValuesForCheck() : nullptr;
}
