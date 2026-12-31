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
#include <new>

//! returns how many times fork() was called on the way from the first process to this one (see QoreForkHandlers.h)
DLLLOCAL unsigned qore_fork_get_generation();

#ifdef DEBUG
//! called by a thread that makes a result once, at the point named; a test can hold the thread there while it forks
/** See dbg_prepare_hold() in ql_debug.cpp */
DLLLOCAL void qore_dbg_prepare_point(const char* point);
//! Debug-only: the number of times that a child made the names resolved for the contexts of an AOT module new
DLLLOCAL extern std::atomic<int> qore_dbg_resolutions_renewed;
//! Debug-only: the number of lists of a hashdecl's members with code initializers that were made too early
DLLLOCAL extern std::atomic<int> qore_dbg_code_init_lists_invalidated;
#endif

//! the lock and the condition of the calls of QoreRetryableOnce that wait for another thread's action
/** One pair for all flags: a call waits only while another thread runs the action of the same flag (two threads lower
    the same function at the same time), which is rare, and a wake-up for another flag only makes it check its flag
    again

    The pair is never destroyed: code run by static destructors and atexit handlers (the global Program of a module
    that a static object deletes at exit) can still lower code to IR after the pair was first used, and with libc++
    a destroyed std::mutex cannot be locked again (std::system_error "mutex lock failed", which ends the process in
    the destructor of ReleaseHelper)

    A child process of fork() gets the pair free and without waiting threads (see design/fork-handlers.md)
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

    A thread that runs the action does not exist in a child process that another thread creates with fork() meanwhile:
    its claim ends there, and the first call in the child runs the action again.  The action must therefore store its
    results only when it is complete, or so that a new run replaces what an earlier one stored.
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
    enum : unsigned {
        //! the action has not completed and is not running
        Idle = 0,
        //! the action has completed
        Done = 1,
        //! a thread of the process of generation 0 runs the action; see running()
        Running = 2,
    };

    //! the state of the flag
    std::atomic<unsigned> state{Idle};

    //! returns the state of a flag whose action a thread of this process runs
    /** A state above Running that is another one was set by a thread of a parent process: it does not exist in this
        process (an action never calls fork()).  Every fork() starts a new generation, also one that left only
        threads behind that %Qore does not know, which can run an action too.
    */
    DLLLOCAL static unsigned running() {
        return Running + qore_fork_get_generation();
    }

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
        const unsigned mine = running();
        unsigned s = state.load(std::memory_order_acquire);
        while (true) {
            if (s == Done) {
                return false;
            }
            if (s != mine) {
                // not claimed, or claimed by a thread that does not exist in this process
                if (state.compare_exchange_weak(s, mine, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return true;
                }
                continue;
            }
            // another thread runs the action: wait until it has returned; the state is stored under the lock, so
            // the wake-up of a release after the check cannot be lost
            QoreRetryableOnceSync& sync = QoreRetryableOnceSync::get();
            std::unique_lock<std::mutex> l(sync.m);
            sync.cond.wait(l, [this, mine] () { return state.load(std::memory_order_acquire) != mine; });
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

//! A lock of one object under which a result is made once, which a child process of fork() can always take
/** A thread of the parent process that held the lock when another one called fork() does not exist in the child: the
    first thread of the child that takes the lock creates it again.  The holder must therefore make its result apart
    and store it at the end, so that a new holder finds either the result or what it is made from.  The holder must
    not call fork() (it runs no %Qore code).

    A holder that changes data in several steps instead asks wasAbandoned() before it uses the data: the data that a
    thread of the parent process was changing is not used any more, also not destroyed.

    There are too many of these locks to register each one with a fork handler (see QoreForkHandlers.h).
*/
class QoreForkSafeMutex {
public:
    DLLLOCAL QoreForkSafeMutex() = default;

    QoreForkSafeMutex(const QoreForkSafeMutex&) = delete;
    QoreForkSafeMutex& operator=(const QoreForkSafeMutex&) = delete;

    DLLLOCAL void lock() {
        if (generation.load(std::memory_order_acquire) != qore_fork_get_generation()) [[unlikely]] {
            repair();
        }
        m.lock();
    }

    DLLLOCAL void unlock() {
        m.unlock();
    }

    //! Returns true if a thread that does not exist in this process held the lock when the process was created
    /** The data that the lock protects can then be half changed.  Called with the lock held; the answer stays true
        until clearAbandoned() is called, also in the child processes of this one.
    */
    DLLLOCAL bool wasAbandoned() const {
        return abandoned;
    }

    //! Called with the lock held after the data was replaced
    DLLLOCAL void clearAbandoned() {
        abandoned = false;
    }

private:
    std::mutex m;
    //! true if the lock was held in the parent process by a thread that does not exist in this one
    bool abandoned = false;
    //! the generation of the process that created the lock
    std::atomic<unsigned> generation{qore_fork_get_generation()};

    //! creates the lock again in a child process
    /** Once in each child: a lock is only taken after its generation is the one of the process, so that no thread of
        the child can hold it here
    */
    DLLLOCAL void repair() {
        std::lock_guard<std::mutex> l(QoreRetryableOnceSync::get().m);
        if (generation.load(std::memory_order_relaxed) != qore_fork_get_generation()) {
            // no thread of this process holds it yet: if it is held, its holder does not exist here
            if (m.try_lock()) {
                m.unlock();
            } else {
                abandoned = true;
            }
            new (&m) std::mutex();
            generation.store(qore_fork_get_generation(), std::memory_order_release);
        }
    }
};

#endif
