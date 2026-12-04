/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreRetryableOnce.h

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_INTERN_QORERETRYABLEONCE_H
#define _QORE_INTERN_QORERETRYABLEONCE_H

#include "qore/common.h"

#include <atomic>
#include <condition_variable>
#include <mutex>

//! the lock and the condition of the calls of QoreRetryableOnce that wait for another thread's action
/** One pair for all flags: a call waits only while another thread runs the action of the same flag (two threads lower
    the same function at the same time), which is rare, and a wake-up for another flag only makes it check its flag
    again

    The pair is never destroyed: code run by static destructors and atexit handlers (the global Program of a module
    that a static object deletes at exit) can still lower code to IR after the pair was first used, and with libc++
    a destroyed std::mutex cannot be locked again (std::system_error "mutex lock failed", which ends the process in
    the destructor of ReleaseHelper)
*/
struct QoreRetryableOnceSync {
    std::mutex m;
    std::condition_variable cond;

    DLLLOCAL static QoreRetryableOnceSync& get() {
        static QoreRetryableOnceSync* sync = new QoreRetryableOnceSync;
        return *sync;
    }
};

//! Runs an action once, as std::call_once(), unless the action reports that it did not complete (qore#8321)
/** The action returns true if it completed: the flag is then set, and every later call returns at once.  An action
    that returns false (an IR lowering stopped by a request pending for its thread: a Program interrupt, a sandbox
    limit, a thread cancellation) or that throws leaves the flag unset, so that a later call runs it again; the calls
    that waited for it then run it themselves, one at a time.  As with std::call_once(), a call made by the action for
    the same flag never returns.

    std::call_once() cannot be used for an action that does not complete: the libstdc++ of targets with gthreads
    (Linux) runs the action in pthread_once(), which does not reset its flag when the action throws, so that every
    later call of the flag blocks.
*/
class QoreRetryableOnce {
public:
    DLLLOCAL QoreRetryableOnce() = default;

    QoreRetryableOnce(const QoreRetryableOnce&) = delete;
    QoreRetryableOnce& operator=(const QoreRetryableOnce&) = delete;

    //! Runs the action unless it has completed: returns when it has completed or this call's run did not complete
    /** @param f the action, which returns true if it completed
    */
    template <typename F>
    DLLLOCAL void call(F&& f) {
        if (state.load(std::memory_order_acquire) == Done || !claim()) {
            return;
        }
        // the flag is released also if the action throws
        ReleaseHelper rh(*this);
        rh.done = f();
    }

    //! Returns true if the action has completed
    DLLLOCAL bool isDone() const {
        return state.load(std::memory_order_acquire) == Done;
    }

private:
    //! the states of the flag
    enum : unsigned char {
        //! the action has not completed and is not running
        Idle,
        //! a thread runs the action
        Running,
        //! the action has completed
        Done,
    };

    //! the state of the flag
    std::atomic<unsigned char> state{Idle};

    //! releases the flag when the action returns or throws
    struct ReleaseHelper {
        QoreRetryableOnce& once;
        //! true if the action completed
        bool done = false;

        DLLLOCAL ReleaseHelper(QoreRetryableOnce& once) : once(once) {
        }

        DLLLOCAL ~ReleaseHelper() {
            once.release(done);
        }
    };

    //! Claims the run of the action; returns false if another thread completed it, waiting while one runs it
    DLLLOCAL bool claim() {
        unsigned char s = state.load(std::memory_order_acquire);
        while (true) {
            if (s == Done) {
                return false;
            }
            if (s == Idle) {
                if (state.compare_exchange_weak(s, Running, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return true;
                }
                continue;
            }
            // another thread runs the action: wait until it has returned; the state is stored under the lock, so
            // the wake-up of a release after the check cannot be lost
            QoreRetryableOnceSync& sync = QoreRetryableOnceSync::get();
            std::unique_lock<std::mutex> l(sync.m);
            sync.cond.wait(l, [this] () { return state.load(std::memory_order_acquire) != Running; });
            s = state.load(std::memory_order_acquire);
        }
    }

    //! Releases the flag claimed by claim(): it is set if the action completed, and the waiting calls are woken
    DLLLOCAL void release(bool done) {
        QoreRetryableOnceSync& sync = QoreRetryableOnceSync::get();
        {
            std::lock_guard<std::mutex> l(sync.m);
            state.store(done ? Done : Idle, std::memory_order_release);
        }
        sync.cond.notify_all();
    }
};

#endif
