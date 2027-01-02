/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HttpClientProgress.h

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

#ifndef _QORE_INTERN_HTTPCLIENTPROGRESS_H
#define _QORE_INTERN_HTTPCLIENTPROGRESS_H

#include <qore/Qore.h>
#include <qore/QoreCondition.h>
#include <qore/QoreThreadLock.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <utility>

class HttpClientConnectionBase;

//! The longest wait in milliseconds for the read pass of a late I/O thread; see HttpClientProgressWait
constexpr int64 QORE_HTTP_READ_PASS_WAIT_MS = 5000;

//! The same for a request whose limit is shorter than QORE_HTTP_READ_PASS_WAIT_MS
constexpr int64 QORE_HTTP_SHORT_READ_PASS_WAIT_MS = 1000;

//! Returns the longest wait in microseconds for the read pass after the given limit in microseconds
/** A short limit must end the request soon after it: the wait is then no longer than the limit and
    QORE_HTTP_SHORT_READ_PASS_WAIT_MS.  The cost is that data that arrived in time is missed if the I/O thread is later
    than that.  A long limit does not keep the caller waiting for minutes.
*/
constexpr int64 qore_http_read_pass_wait_us(int64 limit_us) {
    return limit_us < QORE_HTTP_READ_PASS_WAIT_MS * 1000
        ? std::min<int64>(limit_us, QORE_HTTP_SHORT_READ_PASS_WAIT_MS * 1000)
        : QORE_HTTP_READ_PASS_WAIT_MS * 1000;
}

static_assert(qore_http_read_pass_wait_us(100 * 1000) == 100 * 1000);
static_assert(qore_http_read_pass_wait_us(4 * 1000 * 1000) == 1000 * 1000);
static_assert(qore_http_read_pass_wait_us(5 * 1000 * 1000) == 5 * 1000 * 1000);
static_assert(qore_http_read_pass_wait_us(300 * 1000 * 1000) == 5 * 1000 * 1000);

//! The time when data of one HTTP request was last sent or received
/** Written by the I/O thread when the data of the request's own stream is sent or arrives, and read by the thread that
    waits for the response.  Shared by the completion action, the stream of an HTTP/2 or HTTP/3 session, and the state
    that the caller waits for, so that each of them can end first.
*/
struct HttpClientProgress {
    std::atomic<int64> last_us{0};

    //! Records that data of the request was sent or received; the time never goes back, whatever threads call this
    DLLLOCAL void note() {
        const int64 now_us = q_get_monotonic_us();
        int64 old_us = last_us.load(std::memory_order_relaxed);
        while (old_us < now_us && !last_us.compare_exchange_weak(old_us, now_us, std::memory_order_release,
                std::memory_order_relaxed)) {
        }
    }

    //! Returns the monotonic time in microseconds of the last data; 0 if there was none
    DLLLOCAL int64 get() const {
        return last_us.load(std::memory_order_acquire);
    }
};

//! A thread that waits for the end of a read pass of a connection's I/O thread
/** The lock order is the lock of this object, then the lock that the thread waits with: detach() must be called without
    the latter
*/
class HttpClientReadPassWaiter {
public:
    DLLLOCAL HttpClientReadPassWaiter(QoreThreadLock& lck, QoreCondition& cond) : lck(&lck), cond(&cond) {
    }

    //! Wakes the thread, if it still waits; called in the I/O thread
    DLLLOCAL void done() {
        std::lock_guard<std::mutex> lg(m);
        if (!cond) {
            return;
        }
        AutoLocker al(lck);
        finished = true;
        cond->broadcast();
    }

    //! The lock and the condition are not used after this call
    DLLLOCAL void detach() {
        std::lock_guard<std::mutex> lg(m);
        lck = nullptr;
        cond = nullptr;
    }

    //! Returns true if the read pass has ended; called with the lock that the thread waits with
    DLLLOCAL bool isDone() const {
        return finished;
    }

private:
    std::mutex m;
    QoreThreadLock* lck;
    QoreCondition* cond;
    //! guarded by the lock that the thread waits with
    bool finished = false;
};

//! Asks the I/O thread of a connection to read what has arrived, and to tell \a waiter when there is no more
/** @return false if the connection cannot be asked (it has closed, or it is not an HTTP client connection of the
    library)
*/
DLLLOCAL bool qore_http_client_request_read_pass(HttpClientConnectionBase* conn,
        const std::shared_ptr<HttpClientReadPassWaiter>& waiter);

//! Waits with a limit on the time in which no data of an HTTP request is sent or received
/** The limit starts when the wait starts, so that the time that the caller took before it does not count, and again
    with all data of the request.  The I/O thread only records the time of the data: the waiting thread sleeps until
    the limit could have passed, and then looks at the record.

    Data can have arrived that a late I/O thread has not read yet.  When the limit has passed, the I/O thread is asked
    for one more read pass, which is waited for no longer than qore_http_read_pass_wait_us(): there is no answer while
    the connection has more to read, as with other streams of a busy HTTP/2 or HTTP/3 connection.  So a wait without
    any data of the request ends after the limit at the earliest, and that time later at the latest.
*/
class HttpClientProgressWait {
public:
    /** @param limit_ms the limit in milliseconds; none if it is not positive
        @param progress the record of the request; can be nullptr
        @param conn the connection of the request, which must exist as long as this object; nullptr if the caller does
        not have it: no read pass is requested then
    */
    DLLLOCAL HttpClientProgressWait(int64 limit_ms, std::shared_ptr<HttpClientProgress> progress,
            HttpClientConnectionBase* conn) : limit_us(limit_ms > 0 ? std::min(limit_ms, MAX_LIMIT_MS) * 1000 : 0),
            progress(std::move(progress)), conn(conn) {
    }

    //! Waits until \a ready returns true
    /** @param lck the lock, which the caller holds; it is released for a moment when a read pass is requested and
        when a wait that requested one ends, so the caller looks at its state again
        @param cond the condition that is signaled when \a ready can have changed
        @param xsink raises an exception if the wait was interrupted
        @param ready called with the lock held

        @return 0, QORE_COND_RESULT_TIMEOUT or QORE_COND_RESULT_INTERRUPTED
    */
    template <typename Ready>
    DLLLOCAL int wait(QoreThreadLock& lck, QoreCondition& cond, ExceptionSink* xsink, Ready ready) {
        const int64 start_us = q_get_monotonic_us();
        // the time of the last data when the read pass was requested
        int64 asked_last_us = -1;
        // the end of the wait for the read pass
        int64 pass_end_us = 0;
        PassHolder pass(lck);
        while (!ready()) {
            int64 wait_ms = -1;
            if (limit_us) {
                const int64 last_us = std::max(start_us, progress ? progress->get() : (int64)0);
                const int64 now_us = q_get_monotonic_us();
                int64 left_us = last_us + limit_us - now_us;
                if (left_us <= 0) {
                    if (asked_last_us != last_us) {
                        asked_last_us = last_us;
                        pass_end_us = now_us + qore_http_read_pass_wait_us(limit_us);
                        if (!pass.request(cond, conn)) {
                            return ready() ? 0 : QORE_COND_RESULT_TIMEOUT;
                        }
                        // the lock was released
                        continue;
                    }
                    left_us = pass_end_us - now_us;
                    if (pass.isDone() || left_us <= 0) {
                        return QORE_COND_RESULT_TIMEOUT;
                    }
                }
                wait_ms = (left_us + 999) / 1000;
            }
            if (cond.waitWithInterrupt(&lck, wait_ms, xsink) == QORE_COND_RESULT_INTERRUPTED) {
                return QORE_COND_RESULT_INTERRUPTED;
            }
        }
        return 0;
    }

private:
    //! keeps the sum of a time and the limit in range
    static constexpr int64 MAX_LIMIT_MS = INT64_MAX / 4000;

    int64 limit_us;
    std::shared_ptr<HttpClientProgress> progress;
    HttpClientConnectionBase* conn;

    //! Holds the request for a read pass; everything is called with the lock held
    /** request() and the destructor release the lock for a moment.  Nothing that runs meanwhile releases a Qore value
        or calls Qore code, which could delete the object that has the lock or call fork() while this thread is counted
        as waiting; keep it so.
    */
    class PassHolder {
    public:
        DLLLOCAL explicit PassHolder(QoreThreadLock& lck) : lck(lck) {
        }

        DLLLOCAL ~PassHolder() {
            if (waiter) {
                Unlocker ul(lck);
                waiter->detach();
            }
        }

        PassHolder(const PassHolder&) = delete;
        PassHolder& operator=(const PassHolder&) = delete;

        DLLLOCAL bool request(QoreCondition& cond, HttpClientConnectionBase* conn) {
            if (!conn) {
                return false;
            }
            Unlocker ul(lck);
            if (waiter) {
                waiter->detach();
                waiter.reset();
            }
            waiter = std::make_shared<HttpClientReadPassWaiter>(lck, cond);
            return qore_http_client_request_read_pass(conn, waiter);
        }

        DLLLOCAL bool isDone() const {
            return waiter && waiter->isDone();
        }

    private:
        struct Unlocker {
            QoreThreadLock& lck;

            DLLLOCAL explicit Unlocker(QoreThreadLock& lck) : lck(lck) {
                lck.unlock();
            }

            DLLLOCAL ~Unlocker() {
                lck.lock();
            }
        };

        QoreThreadLock& lck;
        std::shared_ptr<HttpClientReadPassWaiter> waiter;
    };
};

//! The threads that wait for the end of a read pass of one connection
class HttpClientReadPassWaiters {
public:
    typedef std::list<std::weak_ptr<HttpClientReadPassWaiter>> List;

    DLLLOCAL void add(const std::shared_ptr<HttpClientReadPassWaiter>& waiter) {
        std::lock_guard<std::mutex> lg(m);
        // those of waits that have ended are removed
        waiters.remove_if([](const std::weak_ptr<HttpClientReadPassWaiter>& w) { return w.expired(); });
        waiters.push_back(waiter);
    }

    //! Takes all of them
    DLLLOCAL List take() {
        List rv;
        std::lock_guard<std::mutex> lg(m);
        rv.swap(waiters);
        return rv;
    }

    //! Puts back what take() returned; allocates nothing
    DLLLOCAL void putBack(List& l) {
        std::lock_guard<std::mutex> lg(m);
        waiters.splice(waiters.begin(), l);
    }

    //! Tells the given threads that the read pass has ended; called in the I/O thread without a lock of the operation
    DLLLOCAL static void finish(const List& l) {
        for (const auto& w : l) {
            if (std::shared_ptr<HttpClientReadPassWaiter> p = w.lock()) {
                p->done();
            }
        }
    }

private:
    std::mutex m;
    List waiters;
};

#endif
