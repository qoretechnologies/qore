/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file quiescentwaitprobe-module.cpp the test module of QoreQuiescentWaitHelper (qore#8758)

    Test scaffolding: the module \c quiescentwaitprobe is built into the build tree but never installed.  It blocks in
    waits of its own, as a binary module that receives messages does, made with or without the public
    QoreQuiescentWaitHelper, so that the tests can check that only a wait made with the helper lets the retired
    declarations of deleted Programs be freed.  It uses the public API only.

    Namespace \c QuiescentWaitProbe:
    - <tt>wait(bool quiescent, bool nested): int</tt>: blocks until release() is called; with \a quiescent,
      the wait is made with the helper (and with \a nested, with two of them, one inside the other); returns the
      number of releases
    - <tt>waitBlocked(int count): nothing</tt>: blocks until \a count waits of wait() and waitLoop() have been entered
      since reset(), counting each round of waitLoop() (no polling)
    - <tt>release(): nothing</tt>: releases the waits that are blocked
    - <tt>reset(): nothing</tt>: resets the count of the waits entered
    - <tt>waitLoop(int n, bool quiescent): int</tt>: waits for \a n releases, with a helper made in each round
    - <tt>throwThrough(): bool</tt>: throws a C++ exception through the scope of a helper and catches it after it;
      returns @ref True
    - <tt>errnoKept(): bool</tt>: sets \c errno in the scope of a helper; returns @ref True if it is unchanged after
      the helper's destructor (which frees what it can)
    - <tt>waitCancellable(): nothing</tt>: waits with the helper for the cancellation wakeup descriptor until the
      thread is cancelled; the exception is raised after the helper's scope
    - <tt>foreignThread(): bool</tt>: makes a helper in a thread that is registered with %Qore and runs no %Qore
      code; returns @ref True when the thread has ended
    - <tt>deregisterInScope(bool reregister): bool</tt>: deregisters a foreign thread inside a helper's scope (a
      misuse: the helper must not span q_deregister_foreign_thread()), with \a reregister registers the thread again
      before the helper is destroyed; returns @ref True if the thread's registration calls succeeded
    - <tt>callUnder(code c): auto</tt>: calls \a c in the scope of a helper: a misuse, which debug builds count with
      dbg_quiescent_wait_misuse() armed
    - <tt>hold(auto v): nothing</tt> and <tt>releaseUnder(): nothing</tt>: keeps a reference to \a v, and releases it
      in the scope of a helper: a misuse if it was the last reference to an object with a destructor
    - constant \c HasHelper: @ref True if the module was built with QoreQuiescentWaitHelper

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#include <qore/Qore.h>

#include <errno.h>
#include <poll.h>

#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>

#ifndef _QORE_HAS_QUIESCENT_WAIT_HELPER
#error the quiescentwaitprobe module tests QoreQuiescentWaitHelper
#endif

namespace {
//! the state of the waits of the module: the module's own lock and condition, as a module that receives messages has
struct ProbeState {
    std::mutex m;
    std::condition_variable cv;
    //! the number of calls of release()
    int64 releases = 0;
    //! the number of waits entered since reset()
    int64 entered = 0;
};

ProbeState* state = nullptr;

//! the value kept by hold(); guarded by state->m
AbstractQoreNode* held = nullptr;

QoreNamespace* module_ns = nullptr;

//! enters a wait and waits for the release after \a seen; the lock is held
void wait_release(std::unique_lock<std::mutex>& l, int64 seen) {
    ++state->entered;
    state->cv.notify_all();
    // the predicate runs in the scope of the caller's helper: it reads the module's own data only
    state->cv.wait(l, [seen] () { return state->releases > seen; });
}
}

static QoreValue f_wait(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    bool quiescent = get_param_value(args, 0).getAsBool();
    bool nested = get_param_value(args, 1).getAsBool();
    std::unique_lock<std::mutex> l(state->m);
    int64 seen = state->releases;
    if (!quiescent) {
        wait_release(l, seen);
    } else if (!nested) {
        QoreQuiescentWaitHelper qwh;
        wait_release(l, seen);
    } else {
        QoreQuiescentWaitHelper outer;
        {
            QoreQuiescentWaitHelper inner;
            wait_release(l, seen);
        }
        // still in the outer wait: the thread stays quiescent until it is left; the second release since the call
        // ends it, whether or not it was made before the inner wait ended
        wait_release(l, seen + 1);
    }
    return state->releases;
}

static QoreValue f_wait_blocked(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 count = get_param_value(args, 0).getAsBigInt();
    std::unique_lock<std::mutex> l(state->m);
    QoreQuiescentWaitHelper qwh;
    state->cv.wait(l, [count] () { return state->entered >= count; });
    return QoreValue();
}

static QoreValue f_release(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> l(state->m);
    ++state->releases;
    state->cv.notify_all();
    return QoreValue();
}

static QoreValue f_reset(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> l(state->m);
    state->entered = 0;
    return QoreValue();
}

static QoreValue f_wait_loop(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    int64 n = get_param_value(args, 0).getAsBigInt();
    bool quiescent = get_param_value(args, 1).getAsBool();
    std::unique_lock<std::mutex> l(state->m);
    // each round ends with its own release counted from the call: the releases can all be made before the thread
    // starts its next round (as the test's cleanup does after a failure), so a round must not count from the value it
    // reads when it starts
    int64 base = state->releases;
    for (int64 i = 0; i < n; ++i) {
        int64 seen = base + i;
        if (quiescent) {
            QoreQuiescentWaitHelper qwh;
            wait_release(l, seen);
        } else {
            wait_release(l, seen);
        }
    }
    return n;
}

static QoreValue f_throw_through(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    try {
        QoreQuiescentWaitHelper qwh;
        throw std::runtime_error("thrown through a quiescent wait");
    } catch (std::runtime_error&) {
        // the helper was destroyed by the unwinding: the thread is in no quiescent wait here
        return true;
    }
}

static QoreValue f_errno_kept(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    {
        QoreQuiescentWaitHelper qwh;
        // as a blocking call that fails sets it
        errno = EAGAIN;
    }
    return errno == EAGAIN;
}

static QoreValue f_wait_cancellable(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreCancelWakeupHelper cwh(xsink, "quiescent probe wait");
    if (*xsink) {
        return QoreValue();
    }
    if (cwh.fd() < 0) {
        return xsink->raiseException("QUIESCENT-PROBE-ERROR", "no cancellation wakeup descriptor on this platform");
    }
    {
        std::lock_guard<std::mutex> l(state->m);
        ++state->entered;
        state->cv.notify_all();
    }
    while (true) {
        struct pollfd pfd = {cwh.fd(), POLLIN, 0};
        int rc;
        {
            QoreQuiescentWaitHelper qwh;
            rc = poll(&pfd, 1, -1);
        }
        // the exception is raised after the quiescent wait
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return xsink->raiseErrnoException("QUIESCENT-PROBE-ERROR", errno, "poll() failed");
        }
        if (pfd.revents && qore_cancel_wakeup_check(xsink, "quiescent probe wait")) {
            return QoreValue();
        }
    }
}

static QoreValue f_foreign_thread(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    bool ok = false;
    std::thread t([&ok] () {
        if (q_register_foreign_thread() < 0) {
            return;
        }
        {
            // a registered thread outside an entry publishes no epoch: the helper changes nothing
            QoreQuiescentWaitHelper qwh;
            QoreQuiescentWaitHelper nested;
        }
        ok = !q_deregister_foreign_thread();
    });
    {
        // a wait of this thread made for the program
        QoreQuiescentWaitHelper qwh;
        t.join();
    }
    return ok;
}

static QoreValue f_deregister_in_scope(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    bool reregister = get_param_value(args, 0).getAsBool();
    bool ok = false;
    std::thread t([&ok, reregister] () {
        if (q_register_foreign_thread() < 0) {
            return;
        }
        {
            QoreQuiescentWaitHelper outer;
            {
                QoreQuiescentWaitHelper qwh;
                // a misuse: the scopes are left after the thread's data was freed, which they must not write to
                // (debug builds assert, or count the misuse while armed)
                if (q_deregister_foreign_thread()) {
                    return;
                }
                if (reregister) {
                    // the new thread data can be allocated at the address of the freed one
                    if (q_register_foreign_thread() < 0) {
                        return;
                    }
                }
            }
        }
        // the thread is registered again, or is not: the left scopes changed nothing in its data
        ok = reregister ? !q_deregister_foreign_thread() : true;
    });
    t.join();
    return ok;
}

static QoreValue f_call_under(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    const ResolvedCallReferenceNode* c = get_param_value(args, 0).get<const ResolvedCallReferenceNode>();
    ValueHolder rv(xsink);
    {
        // a misuse: Qore code runs in the scope
        QoreQuiescentWaitHelper qwh;
        rv = c->invoke(nullptr, xsink);
    }
    return rv.release();
}

static QoreValue f_hold(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreValue v = get_param_value(args, 0);
    AbstractQoreNode* n = v.hasNode() ? v.getInternalNode()->refSelf() : nullptr;
    AbstractQoreNode* old;
    {
        std::lock_guard<std::mutex> l(state->m);
        old = held;
        held = n;
    }
    if (old) {
        old->deref(xsink);
    }
    return QoreValue();
}

static QoreValue f_release_under(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    AbstractQoreNode* n;
    {
        std::lock_guard<std::mutex> l(state->m);
        n = held;
        held = nullptr;
    }
    if (n) {
        // a misuse if it is the last reference to an object with a destructor
        QoreQuiescentWaitHelper qwh;
        n->deref(xsink);
    }
    return QoreValue();
}

static void quiescentwaitprobe_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    state = new ProbeState;
    module_ns = new QoreNamespace("QuiescentWaitProbe");
    module_ns->addConstant("HasHelper", true);
    module_ns->addBuiltinVariant("wait", f_wait, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 2, boolTypeInfo,
        QORE_PARAM_NO_ARG, "quiescent", boolTypeInfo, QORE_PARAM_NO_ARG, "nested");
    module_ns->addBuiltinVariant("waitBlocked", f_wait_blocked, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "count");
    module_ns->addBuiltinVariant("release", f_release, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
    module_ns->addBuiltinVariant("reset", f_reset, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
    module_ns->addBuiltinVariant("waitLoop", f_wait_loop, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 2,
        bigIntTypeInfo, QORE_PARAM_NO_ARG, "n", boolTypeInfo, QORE_PARAM_NO_ARG, "quiescent");
    module_ns->addBuiltinVariant("throwThrough", f_throw_through, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo);
    module_ns->addBuiltinVariant("errnoKept", f_errno_kept, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo);
    module_ns->addBuiltinVariant("waitCancellable", f_wait_cancellable, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    module_ns->addBuiltinVariant("foreignThread", f_foreign_thread, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo);
    module_ns->addBuiltinVariant("deregisterInScope", f_deregister_in_scope, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo,
        1, boolTypeInfo, QORE_PARAM_NO_ARG, "reregister");
    module_ns->addBuiltinVariant("callUnder", f_call_under, QCF_NO_FLAGS, QDOM_DEFAULT, autoTypeInfo, 1,
        codeTypeInfo, QORE_PARAM_NO_ARG, "c");
    module_ns->addBuiltinVariant("hold", f_hold, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1, autoTypeInfo,
        QORE_PARAM_NO_ARG, "v");
    module_ns->addBuiltinVariant("releaseUnder", f_release_under, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
}

static void quiescentwaitprobe_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    rns->addNamespace(module_ns->copy());
}

static void quiescentwaitprobe_module_delete() {
    if (held) {
        ExceptionSink xsink;
        held->deref(&xsink);
        held = nullptr;
    }
    delete module_ns;
    module_ns = nullptr;
    delete state;
    state = nullptr;
}

extern "C" DLLEXPORT void quiescentwaitprobe_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "quiescentwaitprobe";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "test module for QoreQuiescentWaitHelper";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = quiescentwaitprobe_module_init;
    mod_info.ns_init = quiescentwaitprobe_module_ns_init;
    mod_info.del = quiescentwaitprobe_module_delete;
    mod_info.license = QL_MIT;
}
