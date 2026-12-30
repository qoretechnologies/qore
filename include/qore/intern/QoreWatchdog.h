/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreWatchdog.h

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

#ifndef _QORE_INTERN_QOREWATCHDOG_H
#define _QORE_INTERN_QOREWATCHDOG_H

#include <atomic>
#include <cstdint>
#include <map>
#include <pthread.h>
#include <sys/types.h>
#include <vector>

//! An event that the process-wide watchdog thread handles at a time (see QoreWatchdog)
/** The watchdog's event map holds no reference: an event removes itself from the map (QoreWatchdog::unschedule())
    before it is destroyed, and the watchdog acts only on an event that it could reference with tryRefEvent(), which
    it calls with the watchdog lock held.  The lock therefore keeps an event in the map alive: its destructor waits
    for the lock to remove it.

    Implemented by the sandbox call budgets (QoreSandboxCallBudget: wall-time deadlines and CPU-time checks) and the
    deadlines of cancellation scopes (qore_cancel_scope); see "The watchdog" in design/sandbox-resource-limits.md.
*/
class QoreTimedEvent {
public:
    //! References the event unless its last reference is gone; returns true if referenced
    /** Called with the watchdog lock held; must take no lock
    */
    DLLLOCAL virtual bool tryRefEvent() = 0;

    //! Dereferences an event referenced with tryRefEvent(); called without the watchdog lock
    DLLLOCAL virtual void derefEvent() = 0;

    //! Dereferences an event referenced with tryRefEvent() unless the reference is its last; returns true if done
    /** Called with the watchdog lock held; must take no lock (see derefNotLast())
    */
    DLLLOCAL virtual bool derefEventNotLast() = 0;

    //! Handles the event's time; called with the watchdog lock held and the event referenced
    /** Must take no lock: the watchdog lock is a leaf.  Work that needs another lock (setting a thread's cancellation
        bits) is done in fireEvent(), which the watchdog calls once the lock has been released.

        @param now the current monotonic time (q_get_monotonic_us())

        @return the time of the event's next event, or 0 for none (the event is then no longer scheduled)

        @throw std::bad_alloc no memory: the event stays scheduled at its current time and is handled again in the
        next iteration of the watchdog, after fireEvent() has been called for it
    */
    DLLLOCAL virtual int64 onEvent(int64 now) = 0;

    //! Completes the work of onEvent() without the watchdog lock; called once after each onEvent() call
    /** The event is still referenced; never throws
    */
    DLLLOCAL virtual void fireEvent() = 0;

    //! Called for each scheduled event in the parent just before a fork(), with the watchdog lock held
    /** For what the child cannot read any more, such as the CPU time of the parent's threads; must take no lock and
        allocate nothing
    */
    DLLLOCAL virtual void beforeFork() {
    }

    //! Called for each scheduled event in a child created with fork(), with the watchdog lock held
    /** Called before the watchdog thread is started again; must take no lock and allocate nothing

        @param tid the TID of the forking thread, the only one that exists in the child
    */
    DLLLOCAL virtual void afterFork(int tid) {
    }

    //! Returns true while the event is in the watchdog's event map; the watchdog lock must be held
    DLLLOCAL bool isScheduled() const {
        return scheduled;
    }

protected:
    DLLLOCAL QoreTimedEvent() = default;

    //! Drops a reference of \a refs unless it is the last; returns true if dropped; takes no lock
    DLLLOCAL static bool derefNotLast(std::atomic<int>& refs) {
        int count = refs.load(std::memory_order_relaxed);
        while (count > 1) {
            if (refs.compare_exchange_weak(count, count - 1, std::memory_order_release, std::memory_order_relaxed)) {
                return true;
            }
        }
        return false;
    }
    DLLLOCAL ~QoreTimedEvent() = default;

    DLLLOCAL QoreTimedEvent(const QoreTimedEvent&) = delete;
    DLLLOCAL QoreTimedEvent& operator=(const QoreTimedEvent&) = delete;

private:
    friend class QoreWatchdog;

    //! the event's entry in the event map; valid while scheduled is set (watchdog lock)
    std::multimap<int64, QoreTimedEvent*>::iterator pos;
    //! the time of the event while it is scheduled; guarded by the watchdog lock
    int64 next_us = 0;
    //! true while the event is in the event map; guarded by the watchdog lock
    bool scheduled = false;
};

//! The process-wide thread that handles timed events (QoreTimedEvent)
/** It waits on a condition for the earliest event; a new earliest event signals it, so there is no polling interval.
    At an event's time it references the event, calls QoreTimedEvent::onEvent() under its lock, reschedules the event
    at the time returned, and once the lock is released calls QoreTimedEvent::fireEvent() and dereferences it.

    The lock is a leaf: nothing else is acquired while it is held.  The thread (named \c qore-watchdog) is started on
    the first scheduled event, stopped by qore_cleanup(), and started again on demand in a child created with fork(),
    like the condition waker.
*/
class QoreWatchdog {
public:
    DLLLOCAL QoreWatchdog() = default;

    DLLLOCAL ~QoreWatchdog() {
        // qore_cleanup() stops the thread; this covers a host that reaches static destruction without it
        stop();
    }

    DLLLOCAL QoreWatchdog(const QoreWatchdog&) = delete;
    DLLLOCAL QoreWatchdog& operator=(const QoreWatchdog&) = delete;

    //! Starts the thread in this process if it is not running; lck must be held
    /** @return 0 for OK, -1 with errno set if the thread cannot be started (also once qore_cleanup() has stopped it
        for good)
    */
    DLLLOCAL int ensureStartedLocked();

    //! (Re)schedules the event at \a next (0: unschedules it); lck must be held
    /** Does not start the thread (see ensureStartedLocked())

        @return 0 for OK, -1 if there is no memory (nothing is changed)
    */
    DLLLOCAL int scheduleLocked(QoreTimedEvent* event, int64 next);

    //! Removes the event from the event map if it is there; lck must be held
    DLLLOCAL void unscheduleLocked(QoreTimedEvent* event);

    //! Removes the event from the event map if it is there; acquires lck
    DLLLOCAL void unschedule(QoreTimedEvent* event);

    //! Stops the thread; called by qore_cleanup()
    DLLLOCAL void stop();

    //! Acquires the lock before a fork() and calls QoreTimedEvent::beforeFork() for the scheduled events
    DLLLOCAL void prepareFork();

    //! Starts the thread in a child created with fork() if events are scheduled
    /** Calls QoreTimedEvent::afterFork() for the scheduled events first.  Also drops the references of the events that
        the parent's watchdog had handled but not fired yet when the process forked: their requests are made again by
        the threads that they were for, if those exist in the child
        (only the forking thread does; see qore_cancel_after_fork())
    */
    DLLLOCAL void afterFork();

    //! Makes the watchdog usable in the child after fork(), where its thread does not exist
    /** The lock was acquired before fork(); the thread is started again when it is next needed
    */
    DLLLOCAL void forkChild();

    //! the watchdog's lock; a leaf lock
    QoreThreadLock lck;

private:
    QoreCondition cond;
    //! the scheduled events by their time; no references are held (see QoreTimedEvent)
    std::multimap<int64, QoreTimedEvent*> events;
    //! the events handled by onEvent() that the thread has not fired yet, referenced; changed under lck, so that a
    //! child created with fork() finds the events whose references it must drop (see afterFork())
    std::vector<QoreTimedEvent*> firing;
    //! the event that the thread fires, referenced, until the reference is dropped; changed under lck, so that a child
    //! created with fork() can drop the reference (see afterFork())
    QoreTimedEvent* in_flight = nullptr;
    pthread_t native_id{};
    pid_t started_pid = 0;
    bool started = false;
    bool stopping = false;

    DLLLOCAL static void* entry(void* arg);

    DLLLOCAL void run();
};

//! the process-wide watchdog
DLLLOCAL extern QoreWatchdog qore_watchdog;

#endif
