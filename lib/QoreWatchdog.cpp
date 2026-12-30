/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreWatchdog.cpp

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

// The process-wide watchdog thread of timed events: see "The watchdog" in design/sandbox-resource-limits.md

#include <qore/Qore.h>
#include "qore/intern/QoreWatchdog.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreDiagnosticOutput.h"
#include "qore/intern/qore_thread_intern.h"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <new>
#include <unistd.h>

QoreWatchdog qore_watchdog;

int QoreWatchdog::ensureStartedLocked() {
    pid_t pid = getpid();
    if (started && started_pid == pid) {
        return 0;
    }
    // the thread is not started again once qore_cleanup() has stopped it for good: nothing would stop it then, so an
    // event that would need it cannot be handled (qore#6045)
    if (qore_thread_start_closed.load(std::memory_order_acquire)) {
        errno = EAGAIN;
        return -1;
    }
    // after fork() the thread does not exist in this process
    started = stopping = false;
    int rc = q_create_native_worker(&native_id, entry, this);
    if (rc) {
        errno = rc;
        return -1;
    }
    started = true;
    started_pid = pid;
    return 0;
}

int QoreWatchdog::scheduleLocked(QoreTimedEvent* event, int64 next) {
    if (event->scheduled && event->next_us == next) {
        return 0;
    }
    if (!next) {
        unscheduleLocked(event);
        return 0;
    }
    std::multimap<int64, QoreTimedEvent*>::iterator pos;
    try {
        pos = events.emplace(next, event);
    } catch (std::bad_alloc&) {
        return -1;
    }
    unscheduleLocked(event);
    event->pos = pos;
    event->next_us = next;
    event->scheduled = true;
    if (pos == events.begin()) {
        // a new earliest event
        cond.signal();
    }
    return 0;
}

void QoreWatchdog::unscheduleLocked(QoreTimedEvent* event) {
    if (event->scheduled) {
        events.erase(event->pos);
        event->scheduled = false;
    }
}

void QoreWatchdog::unschedule(QoreTimedEvent* event) {
    AutoLocker al(lck);
    unscheduleLocked(event);
}

void QoreWatchdog::stop() {
    {
        AutoLocker al(lck);
        if (!started || started_pid != getpid()) {
            return;
        }
        stopping = true;
        cond.signal();
    }
    int rc = pthread_join(native_id, nullptr);
    if (rc) {
        qore_stderr_printf("qore: cannot join the watchdog thread: %s\n", strerror(rc));
        abort();
    }
    AutoLocker al(lck);
    started = stopping = false;
}

void QoreWatchdog::afterFork() {
    // the events that the parent's watchdog handled and had not fired when the process forked: they are not fired
    // here (the threads that they were for do not exist in the child, except the forking thread, which makes its own
    // requests again: see qore_cancel_after_fork()), and their references are dropped without the lock, which the
    // last dereference takes
    std::vector<QoreTimedEvent*> left;
    QoreTimedEvent* fired;
    {
        AutoLocker al(lck);
        left.swap(firing);
        fired = in_flight;
        in_flight = nullptr;
        const int tid = q_gettid();
        for (auto& i : events) {
            i.second->afterFork(tid);
        }
        if (!events.empty() && ensureStartedLocked()) {
            // the events of the forking thread do not come; the next timed event fails closed if the thread still
            // cannot be started
            qore_stderr_printf("qore: cannot start the watchdog thread in the child process: %s\n", strerror(errno));
        }
    }
    for (QoreTimedEvent* event : left) {
        event->derefEvent();
    }
    if (fired) {
        fired->derefEvent();
    }
}

void QoreWatchdog::prepareFork() {
    lck.lock();
    for (auto& i : events) {
        i.second->beforeFork();
    }
}

void QoreWatchdog::forkChild() {
    started = stopping = false;
    qore_condition_ops(cond).reinitAfterFork();
    // released, so that ThreadSanitizer sees the release (issue #6817)
    lck.unlock();
}

void* QoreWatchdog::entry(void* arg) {
    static_cast<QoreWatchdog*>(arg)->run();
    return nullptr;
}

void QoreWatchdog::run() {
#ifdef QORE_HAVE_THREAD_NAME
    q_set_thread_name("qore-watchdog");
#endif
    // the events handled in an iteration are kept referenced in firing, and fired and dereferenced once the lock has
    // been released
    SafeLocker sl(lck);
    while (!stopping) {
        if (events.empty()) {
            cond.wait(lck);
            continue;
        }
        int64 now = q_get_monotonic_us();
        int64 next = events.begin()->first;
        if (next > now) {
            // round up, so that the wait never ends before the event
            cond.wait2(lck, (next - now + 999) / 1000);
            continue;
        }
        // handle every event whose time has come
        try {
            while (!events.empty() && events.begin()->first <= now) {
                QoreTimedEvent* event = events.begin()->second;
                // allocated before referencing: a reference cannot be dropped under the lock (the last dereference
                // takes it)
                firing.reserve(firing.size() + 1);
                if (!event->tryRefEvent()) {
                    // being destroyed; its destructor waits for the lock to remove it
                    unscheduleLocked(event);
                    continue;
                }
                firing.push_back(event);
                int64 event_next = event->onEvent(now);
                if (scheduleLocked(event, event_next)) {
                    // cannot reschedule (no memory): handled again in the next iteration
                    throw std::bad_alloc();
                }
            }
        } catch (std::bad_alloc&) {
            // the events handled so far are fired below; the rest stay scheduled and are handled in the next
            // iteration
        }
        // the events are fired in the order handled
        std::reverse(firing.begin(), firing.end());
        // each event is moved from firing to in_flight under the lock and fired without it; its reference is then
        // dropped under the lock when it is not the last one, so a child created with fork() meanwhile finds every
        // reference that this thread holds in firing or in_flight and drops it (afterFork()).  The last reference
        // is dropped without the lock, which the destructor takes: a child created between its removal from
        // in_flight and its deletion does not free the event, which nothing else references
        while (!firing.empty()) {
            QoreTimedEvent* event = firing.back();
            firing.pop_back();
            in_flight = event;
            sl.unlock();
            event->fireEvent();
            sl.lock();
            in_flight = nullptr;
            if (!event->derefEventNotLast()) {
                sl.unlock();
                event->derefEvent();
                sl.lock();
            }
        }
    }
}

namespace {
//! the fork handler of the watchdog: its thread is started again in the child when it is needed
class QoreWatchdogForkHandler : public QoreForkHandler {
public:
    QoreWatchdogForkHandler() : QoreForkHandler(QFLR_LEAF, "watchdog") {
    }

    void prepare() noexcept override {
        qore_watchdog.prepareFork();
    }

    void parent() noexcept override {
        qore_watchdog.lck.unlock();
    }

    void child() noexcept override {
        qore_watchdog.forkChild();
    }
};

QoreWatchdogForkHandler watchdog_fork_handler;
}
