/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HttpClientDrainDebug.h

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

#ifndef _QORE_INTERN_HTTPCLIENTDRAINDEBUG_H
#define _QORE_INTERN_HTTPCLIENTDRAINDEBUG_H

#include <qore/Qore.h>

#include <atomic>
#include <cstddef>

#ifdef DEBUG
//! The state of the debug hooks that hold the responses of HTTP/2 and HTTP/3 clients (issue #5839)
/** While responses are held, the HTTP/2 and HTTP/3 client poll operations read and process the data of their
    connections but dispatch no response, so that the completed responses accumulate; a test waits for them with
    dbg_http_client_wait_held_outputs(), and the read pass after the hold dispatches them all at once.  The hold is
    process-wide and covers every response of a client, including the response to an extended CONNECT request; with
    HTTP/2, the data of streaming responses stays in the session, and the held count includes the streaming streams
    that have buffered data.  The state is process-wide: a test that uses it has one client connection.
*/
class QoreHttpClientDrainDebug {
public:
    //! The drain limit set by dbg_http_client_drain_limit(); 0: the limit of the operation
    std::atomic<int> drain_limit{0};

    //! The max_age of the connection managers that HTTPClient objects create, set by dbg_http_client_max_age() (ms);
    //! 0: the default (none)
    std::atomic<int> max_age_ms{0};

    //! The idle timeout of the connection managers that HTTPClient objects create, set by
    //! dbg_http_client_idle_timeout() (ms); 0: the default (#6184)
    std::atomic<int> idle_timeout_ms{0};

    //! The request of a redirect chain (0: the first, n: the one after the nth redirect) of an HTTPClient before
    //! which the client's connection manager is replaced once, set by
    //! dbg_http_client_replace_manager_before_hop(); -1: none (qore#9281)
    /** The request then fails with \c HTTPCLIENT-SHUTDOWN on the manager that it took and is repeated on the client's
        new manager, as when another thread of the client replaces it meanwhile
    */
    std::atomic<int> replace_manager_before_hop{-1};

    //! A URL that the next request of an HTTPClient sets on its client right after it copied the client's URL, set by
    //! dbg_http_client_set_url_after_snapshot(); empty: none (qore#9291)
    /** The request must go on with the copy: a request that read the client's URL again afterwards would combine the
        target of the old URL with the credentials of the new one, as when another thread calls setURL() meanwhile
    */
    std::string set_url_after_snapshot;
    //! Protects \a set_url_after_snapshot
    QoreThreadLock set_url_lock;

    //! Takes the armed URL (empty if none)
    DLLLOCAL std::string takeSetUrlAfterSnapshot() {
        AutoLocker al(set_url_lock);
        std::string rv;
        rv.swap(set_url_after_snapshot);
        return rv;
    }

    //! The points of a request of an HTTPClient at which dbg_http_client_set_proxy_url_at() sets a proxy URL on its
    //! client (qore#9509)
    enum ProxyPoint : int {
        //! between the proxy URL and the Proxy-Authorization value of the request's connection manager
        PROXY_POINT_CONN_MGR = 0,
        //! before the credentials that answer a 407 challenge of the proxy are chosen
        PROXY_POINT_AUTH_CHALLENGE = 1,
        //! right after the request copied the client's URL and proxy URL; the proxy URL is set there as
        //! setProxyURL() sets it, with the client's connection manager detached and closed
        PROXY_POINT_AFTER_SNAPSHOT = 2,
        //! the number of points
        PROXY_POINT_COUNT = 3,
    };

    //! The value of dbg_http_client_set_proxy_url_at() that clears the proxy URL at PROXY_POINT_AFTER_SNAPSHOT, as
    //! clearProxyURL() does, instead of setting one (qore#9509)
    static constexpr const char* PROXY_CLEAR = "-";

    //! The proxy URL that the next request of an HTTPClient sets on its client at each ProxyPoint, set by
    //! dbg_http_client_set_proxy_url_at(); empty: none (qore#9509)
    /** At PROXY_POINT_CONN_MGR and PROXY_POINT_AUTH_CHALLENGE, the proxy URL and its credentials are written as
        another thread's setProxyURL() writes them, before it replaces the client's connection manager; at
        PROXY_POINT_AFTER_SNAPSHOT, setProxyURL() is completed there, or clearProxyURL() for PROXY_CLEAR.  The
        request must go on with its own copy of the proxy URL: a request that read the client's proxy settings again
        afterwards would send the credentials of the new proxy to the old one
    */
    std::string set_proxy_url_at[PROXY_POINT_COUNT];
    //! Protects \a set_proxy_url_at
    QoreThreadLock set_proxy_url_lock;

    //! Takes the proxy URL armed for the given point (empty if none)
    DLLLOCAL std::string takeSetProxyUrlAt(int point) {
        assert(point >= 0 && point < PROXY_POINT_COUNT);
        AutoLocker al(set_proxy_url_lock);
        std::string rv;
        rv.swap(set_proxy_url_at[point]);
        return rv;
    }

    //! The streaming batch set by dbg_http2_client_streaming_batch(); 0: the batch of the operation
    std::atomic<int> streaming_batch{0};

    //! True while the responses of clients are held; checked without the lock first
    std::atomic<bool> hold{false};

    //! The read passes that returned with responses left and no immediate re-poll requested for them
    std::atomic<int64_t> stranded_passes{0};

    //! Debug-only: the number of requests to fail right after they are submitted on a stream, so a test can make an
    //! opportunistic HTTP/3 upgrade fail with the request already on the wire (qore#7247)
    std::atomic<int> fail_after_submit{0};

    //! Debug-only: turns the next request's submit, once it has reached a stream, into a failure with a sandbox
    //! limit's error raised and the thread cancel-raise count bumped but nothing left pending (1), optionally
    //! with the connection also found closed (2), so a test reproduces a non-pending limit raised during the
    //! hand-off to the I/O thread with no clock or network race (qore#7247)
    std::atomic<int> raise_after_submit{0};

    //! Debug-only: the number of opportunistic HTTP/3 upgrades (Alt-Svc) attempted, so a test can confirm a request
    //! took the upgrade path (qore#7247)
    std::atomic<int64_t> alt_svc_upgrades{0};

    //! Debug-only: returns true (consuming one) if the calling request should be failed right after its submit
    DLLLOCAL bool takeFailAfterSubmit() {
        int n = fail_after_submit.load(std::memory_order_acquire);
        while (n > 0 && !fail_after_submit.compare_exchange_weak(n, n - 1, std::memory_order_acq_rel)) {
        }
        return n > 0;
    }

    //! Debug-only: returns the raise-after-submit mode (0 none, 1 raise a non-pending limit, 2 raise + the
    //! connection found closed), consuming it so it fires once
    DLLLOCAL int takeRaiseAfterSubmit() {
        return raise_after_submit.exchange(0, std::memory_order_acq_rel);
    }

    //! Returns the state, which is never destroyed
    DLLLOCAL static QoreHttpClientDrainDebug& get() {
        static QoreHttpClientDrainDebug* state = new QoreHttpClientDrainDebug;
        return *state;
    }

    //! Records the number of completed responses that a read pass found held
    DLLLOCAL void recordHeld(size_t count) {
        AutoLocker al(lock);
        held = count;
        cond.broadcast();
    }

    //! Waits until a read pass found at least the given number of completed responses held
    /** @return false if the wait timed out
    */
    DLLLOCAL bool waitHeld(size_t count, int64_t timeout_ms) {
        int64_t deadline = q_get_monotonic_us() / 1000 + timeout_ms;
        AutoLocker al(lock);
        while (held < count) {
            int64_t remaining = deadline - q_get_monotonic_us() / 1000;
            if (remaining <= 0) {
                return false;
            }
            cond.wait(lock, static_cast<int>(remaining > INT_MAX ? INT_MAX : remaining));
        }
        return true;
    }

    //! Holds the responses of clients from now on, or dispatches them again
    DLLLOCAL void setHold(bool h) {
        AutoLocker al(lock);
        held = 0;
        streaming_left = -1;
        hold.store(h, std::memory_order_release);
    }

    //! Records the number of streaming streams whose buffered data an HTTP/2 client pass left in its session
    DLLLOCAL void recordStreamingLeft(size_t count) {
        AutoLocker al(lock);
        streaming_left = static_cast<int64_t>(count);
        cond.broadcast();
    }

    //! Waits until an HTTP/2 client pass left no buffered data of streaming streams in its session
    /** @return false if the wait timed out
    */
    DLLLOCAL bool waitStreamingDelivered(int64_t timeout_ms) {
        int64_t deadline = q_get_monotonic_us() / 1000 + timeout_ms;
        AutoLocker al(lock);
        while (streaming_left) {
            int64_t remaining = deadline - q_get_monotonic_us() / 1000;
            if (remaining <= 0) {
                return false;
            }
            cond.wait(lock, static_cast<int>(remaining > INT_MAX ? INT_MAX : remaining));
        }
        return true;
    }

    //! Arms the hold of the next request of an HTTPClient between the reservation of its connection's stream and the
    //! submission of the request (dbg_http_client_hold_after_reserve(), #6165)
    DLLLOCAL void armReserveHold(bool arm) {
        AutoLocker al(lock);
        reserve_hold_armed = arm;
        if (!arm) {
            reserve_held = false;
            cond.broadcast();
        }
    }

    //! Holds the calling request if the hold is armed, until releaseReserveHold() (at most a minute); the request
    //! has reserved a stream of its connection and not yet submitted on it
    DLLLOCAL void holdAfterReserve() {
        AutoLocker al(lock);
        if (!reserve_hold_armed) {
            return;
        }
        reserve_hold_armed = false;
        reserve_held = true;
        cond.broadcast();
        int64_t deadline = q_get_monotonic_us() + 60000000;
        while (reserve_held) {
            int64_t remaining_ms = (deadline - q_get_monotonic_us()) / 1000;
            if (remaining_ms <= 0) {
                reserve_held = false;
                break;
            }
            cond.wait(lock, static_cast<int>(remaining_ms));
        }
    }

    //! Waits until a request is held by holdAfterReserve()
    /** @return false if the wait timed out
    */
    DLLLOCAL bool waitReserveHeld(int64_t timeout_ms) {
        int64_t deadline = q_get_monotonic_us() + timeout_ms * 1000;
        AutoLocker al(lock);
        while (!reserve_held) {
            int64_t remaining_ms = (deadline - q_get_monotonic_us()) / 1000;
            if (remaining_ms <= 0) {
                return false;
            }
            cond.wait(lock, static_cast<int>(remaining_ms > INT_MAX ? INT_MAX : remaining_ms));
        }
        return true;
    }

    //! Lets the request held by holdAfterReserve() submit
    DLLLOCAL void releaseReserveHold() {
        AutoLocker al(lock);
        reserve_held = false;
        cond.broadcast();
    }

private:
    QoreThreadLock lock;
    QoreCondition cond;
    //! true if the next request is held after its reservation (see holdAfterReserve())
    bool reserve_hold_armed = false;
    //! true while a request is held after its reservation
    bool reserve_held = false;
    //! the number of completed responses that the last read pass found held
    size_t held = 0;
    //! the number of streaming streams with buffered data that the last HTTP/2 client pass left; -1: none recorded
    int64_t streaming_left = -1;
};
#endif

//! Returns the number of responses that an HTTP/2 or HTTP/3 client poll operation dispatches in one read pass
/** @param dflt the limit of the operation

    In a library-debug build, a test can lower it with dbg_http_client_drain_limit() (issue #5839).
*/
DLLLOCAL inline int qore_http_client_drain_limit(int dflt) {
#ifdef DEBUG
    int limit = QoreHttpClientDrainDebug::get().drain_limit.load(std::memory_order_acquire);
    if (limit > 0) {
        return limit;
    }
#endif
    return dflt;
}

//! Returns the number of streaming streams whose buffered data an HTTP/2 client operation delivers in one pass
/** @param dflt the batch of the operation

    In a library-debug build, a test can lower it with dbg_http2_client_streaming_batch().
*/
DLLLOCAL inline int qore_http2_client_streaming_batch(int dflt) {
#ifdef DEBUG
    int batch = QoreHttpClientDrainDebug::get().streaming_batch.load(std::memory_order_acquire);
    if (batch > 0) {
        return batch;
    }
#endif
    return dflt;
}

//! Requests an immediate re-poll of a client read pass that returns with responses left (issue #5839)
/** No socket event or timer may come for the responses that a read pass leaves in its operation; the pass after
    this one dispatches them.

    @param poll_info the poll info that the pass returns; may be nullptr
    @param remaining true if the pass leaves responses that it has not dispatched
    @param xsink for exceptions
*/
DLLLOCAL inline QoreHashNode* qore_http_client_finish_read_pass(QoreHashNode* poll_info, bool remaining,
        ExceptionSink* xsink) {
    if (poll_info && remaining) {
        poll_info->setKeyValue("poll_timeout_ms", 0, xsink);
    }
    return poll_info;
}

#ifdef DEBUG
//! Counts a read pass that returned with responses left and no immediate re-poll (issue #5839)
/** Called with the poll info that a client read pass returned, where all its returns meet; a pass without a poll
    info ended in an error.  A poll info without \c poll_timeout_ms waits for the socket without a timeout.

    @param poll_info the poll info that the pass returned
    @param remaining true if the operation still has responses that it has not dispatched
*/
DLLLOCAL inline void qore_dbg_http_client_check_read_pass(const QoreHashNode* poll_info, bool remaining) {
    if (!remaining || !poll_info) {
        return;
    }
    QoreValue timeout = poll_info->getKeyValue("poll_timeout_ms");
    if (timeout.isNothing() || timeout.getAsBigInt() != 0) {
        QoreHttpClientDrainDebug::get().stranded_passes.fetch_add(1, std::memory_order_relaxed);
    }
}

//! Returns the number of retired connection managers that an HTTPClient object keeps (qore#9674)
/** @param obj the HTTPClient object
    @param xsink exceptions are raised here
*/
DLLLOCAL int64 qore_http_client_debug_stale_conn_mgr_count(QoreObject* obj, ExceptionSink* xsink);
#endif

#endif
