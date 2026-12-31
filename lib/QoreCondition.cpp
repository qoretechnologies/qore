/*
    QoreCondition.cpp

    Qore Programming Language

    Copyright (C) 2005 - 2026 Qore Technologies, s.r.o.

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
#include <qore/QoreCondition.h>
#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreProgramObjectLockOps.h"

#include <cerrno>
#include <cstring>
#include <mutex>

// On non-Darwin platforms with a monotonic clock, drive timed waits from CLOCK_MONOTONIC instead of
// the default CLOCK_REALTIME so that timeouts measure true elapsed (physical) time and cannot be
// shortened or lengthened by wall-clock steps from NTP / host time adjustments.  The reference clock
// is fixed at compile time so the condition variable (set here) and the absolute deadline computed in
// wait2() always use the same clock.  Darwin uses pthread_cond_timedwait_relative_np() with a relative
// timeout, which is already step-immune, so it needs no clock attribute.
#if !defined(DARWIN) && defined(HAVE_CLOCK_GETTIME) && defined(CLOCK_MONOTONIC)
#define QORE_COND_CLOCK CLOCK_MONOTONIC
#endif

// initializes a condition variable with the clock of the timed waits
static void qore_cond_init(pthread_cond_t& c) {
#ifdef QORE_COND_CLOCK
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    int rc = pthread_condattr_setclock(&attr, QORE_COND_CLOCK);
    // pthread_condattr_setclock(CLOCK_MONOTONIC) is supported on all targeted non-Darwin platforms
    // (glibc, musl); a failure here would desynchronize the cond clock from wait2()'s deadline clock.
    assert(!rc);
    (void)rc;
    pthread_cond_init(&c, &attr);
    pthread_condattr_destroy(&attr);
#else
    pthread_cond_init(&c, nullptr);
#endif
}

// The high bits of the signal counter of a condition are the fork generation of the process that initialized it
// (qore_fork_get_generation()): the threads of the parent that waited on it do not exist in a child process of fork(), but
// the condition still counts them, so that a signal in the child could go to one of them and be lost.  The first use in
// the child initializes the condition again.  The generations repeat only after 2^16 nested calls of fork(), and the
// counter does not reach them (2^48 signals)
static constexpr int QORE_COND_GENERATION_SHIFT = 48;

static inline uint64_t qore_cond_generation() {
    return static_cast<uint64_t>(qore_fork_get_generation() & 0xffff) << QORE_COND_GENERATION_SHIFT;
}

static inline bool qore_cond_is_stale(uint64_t signal_gen) {
    return (signal_gen ^ qore_cond_generation()) >> QORE_COND_GENERATION_SHIFT;
}

// serializes the first uses of conditions, smart locks and queues in a child process; acquired before fork(), as a smart
// lock or a queue that is half renewed could not be told from one that a thread was using at the moment of fork()
static QoreNeverDestroyed<std::mutex> qore_cond_renew_lock;
static QoreNeverDestroyed<QoreForkStdMutex> qore_cond_renew_fork_handler(qore_cond_renew_lock.value,
    QFLR_CONDITION_RENEW, "condition_renew", QFLM_ACQUIRE);

QoreCondition::QoreCondition() {
    qore_cond_init(c);
    signal_gen.store(qore_cond_generation(), std::memory_order_relaxed);
}

bool qore_condition_ops::isStaleImpl(const QoreCondition* b) {
    return qore_cond_is_stale(b->signal_gen.load(std::memory_order_acquire));
}

std::mutex& qore_condition_ops::getRenewLock() {
    return qore_cond_renew_lock.value;
}

void qore_condition_ops::renewImpl(QoreCondition* b) {
    std::lock_guard<std::mutex> lg(qore_cond_renew_lock.value);
    if (isStaleImpl(b)) {
        reinitAfterForkImpl(b);
    }
}

void qore_condition_ops::reinitAfterForkImpl(QoreCondition* b) {
    // the old state is not destroyed: pthread_cond_destroy() would wait for the waiters, which do not exist in the
    // child, and pthread_cond_signal() could wait for them too (glibc); it is reset to the static initializer first,
    // since an implementation may refuse to initialize a condition that is in use (as macOS does for read-write
    // locks)
    static const pthread_cond_t initial = PTHREAD_COND_INITIALIZER;
    b->c = initial;
    qore_cond_init(b->c);
    // marked last: no other thread uses the condition before
    b->signal_gen.store(qore_cond_generation(), std::memory_order_release);
}

QoreCondition::~QoreCondition() {
    // it could wait for the waiters that do not exist in this process (see qore_condition_ops::reinitAfterForkImpl())
    if (!qore_condition_ops::isStaleImpl(this)) {
        pthread_cond_destroy(&c);
    }
}

int QoreCondition::signal() {
    qore_condition_ops(this).renewIfStale();
    signal_gen.fetch_add(1, std::memory_order_release);
    return pthread_cond_signal(&c);
}

int QoreCondition::broadcast() {
    qore_condition_ops(this).renewIfStale();
    signal_gen.fetch_add(1, std::memory_order_release);
    return pthread_cond_broadcast(&c);
}

uint64_t QoreCondition::getSignalGen() const {
    qore_condition_ops(this).renewIfStale();
    return signal_gen.load(std::memory_order_acquire);
}

int QoreCondition::wait(pthread_mutex_t *m) {
    qore_condition_ops(this).renewIfStale();
#ifdef DEBUG
    int rc = pthread_cond_wait(&c, m);
    if (rc) {
        printd(0, "QoreCondition::wait(%p) pthread_cond_wait() returned %d %s\n", m, rc, strerror(rc));
        // print out a backtrace if possible
        qore_machine_backtrace();
    }
    assert(!rc);
    return rc;
#else
    return pthread_cond_wait(&c, m);
#endif
}

// timeout is in milliseconds
int QoreCondition::wait(pthread_mutex_t* m, int timeout_ms) {
    return wait2(m, timeout_ms);
}

// timeout is in milliseconds
int QoreCondition::wait2(pthread_mutex_t* m, int64 timeout_ms) {
    // negative timeouts mean wait indefinitely
    if (timeout_ms < 0) {
        return wait(m);
    }
    qore_condition_ops(this).renewIfStale();
#ifdef DARWIN
    // use more efficient pthread_cond_timedwait_relative_np() on Darwin
    struct timespec tmout;
    tmout.tv_sec = timeout_ms / 1000;
    tmout.tv_nsec = (timeout_ms - tmout.tv_sec * 1000) * 1000000;

#ifndef DEBUG
    return pthread_cond_timedwait_relative_np(&c, m, &tmout);
#else // !DEBUG
    //printd(5, "QoreCondition::wait(%p, %lld) this=%p +trigger=%d.%09d\n", m, timeout_ms, this, tmout.tv_sec, tmout.tv_nsec);
    int rc = pthread_cond_timedwait_relative_np(&c, m, &tmout);
    if (rc && rc != ETIMEDOUT) {
        printd(0, "QoreCondition::wait(m=%p, timeout_ms=%lld) this=%p pthread_cond_timedwait_relative_np() returned %d %s (errno=%d %s)\n", m, timeout_ms, this, rc, strerror(rc), errno, strerror(errno));
        // print out a backtrace if possible
        qore_machine_backtrace();
    }
    assert(!rc || rc == ETIMEDOUT);
    return rc;
#endif // DEBUG
#else // !DARWIN
    struct timespec tmout;

#ifdef DEBUG
    int64 timeout_ms_orig = timeout_ms;
#endif // DEBUG

    // base the absolute deadline on the same clock the condition variable uses (see the ctor):
    // CLOCK_MONOTONIC where available so timeouts are immune to wall-clock steps, else CLOCK_REALTIME.
    int64 base_sec;
    int64 base_nsec;
#ifdef HAVE_CLOCK_GETTIME
    struct timespec now;
#ifdef QORE_COND_CLOCK
    clock_gettime(QORE_COND_CLOCK, &now);
#else
    clock_gettime(CLOCK_REALTIME, &now);
#endif
    base_sec = now.tv_sec;
    base_nsec = now.tv_nsec;
#else
    struct timeval now;
    gettimeofday(&now, 0);
    base_sec = now.tv_sec;
    base_nsec = (int64)now.tv_usec * 1000;
#endif
    int64 secs = timeout_ms / 1000;
    timeout_ms -= secs * 1000;
    int64 nsecs = base_nsec + timeout_ms * 1000000;
    int64 dsecs = nsecs / 1000000000;
    nsecs -= dsecs * 1000000000;
    tmout.tv_sec = base_sec + secs + dsecs;
    tmout.tv_nsec = nsecs;

    // Do not probe ownership with trylock(): it succeeds for an owned recursive mutex,
    // adding a recursion level and preventing pthread_cond_timedwait() from releasing it.
    // As with the untimed path, pthread_cond_timedwait() checks the mutex contract.

#ifndef DEBUG
    return pthread_cond_timedwait(&c, m, &tmout);
#else // !DEBUG
    //printd(5, "QoreCondition::wait(%p, " QLLD ") this=%p now=%d.%09d trigger=%d.%09d\n", m, timeout_ms, this, now.tv_sec, now.tv_nsec, tmout.tv_sec, tmout.tv_nsec);
    int rc = pthread_cond_timedwait(&c, m, &tmout);
    if (rc && rc != ETIMEDOUT) {
        printd(0, "QoreCondition::wait(m=%p, timeout_ms=%d) pthread_cond_timedwait() returned %d %s\n", m, (int)timeout_ms_orig, rc, strerror(rc));
        // print out a backtrace if possible
        qore_machine_backtrace();
    }
    assert(!rc || rc == ETIMEDOUT);
    return rc;
#endif // DEBUG
#endif // DARWIN
}

int QoreCondition::waitWithInterrupt(pthread_mutex_t* m, ExceptionSink* xsink) {
    return waitWithInterrupt(m, -1, xsink);
}

int QoreCondition::waitWithInterrupt(pthread_mutex_t* m, int64 timeout_ms, ExceptionSink* xsink) {
    // see qore_cond_wait_cancellable() and "Condition waits" in design/cooperative-cancellation.md
    return qore_cond_wait_cancellable(*this, m, timeout_ms, xsink, "condition wait");
}

int qore_condition_ops::waitWithInterruptImpl(QoreCondition* b, QoreThreadLock& l, ExceptionSink* xsink, const char* operation, int (*before_block)(void*), void* arg) {
    return qore_cond_wait_cancellable(*b, &l.ptm_lock, -1, xsink, operation, before_block, arg);
}
