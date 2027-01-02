/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HttpConnectionLimit.h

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

#ifndef _QORE_INTERN_HTTPCONNECTIONLIMIT_H
#define _QORE_INTERN_HTTPCONNECTIONLIMIT_H

#include <atomic>
#include <cassert>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

class HttpConnectionLimit;

//! Move-only RAII slot holding one connection counted against an HttpConnectionLimit
/** Releases its count exactly once on release(), reset(), move-overwriting assignment, or destruction.
    release() is lock-free, idempotent, and safe to invoke concurrently from multiple threads on the same
    published slot (e.g. from a QuicSession or Qore wrapper); move operations require single-owner access.
*/
class HttpConnectionSlot {
public:
    HttpConnectionSlot() noexcept = default;

    HttpConnectionSlot(HttpConnectionSlot&& other) noexcept {
        if (other.active_.exchange(false, std::memory_order_acq_rel)) {
            limit_ = std::move(other.limit_);
            is_quic_ = other.is_quic_;
            other.is_quic_ = false;
            active_.store(true, std::memory_order_release);
        } else {
            other.limit_.reset();
            other.is_quic_ = false;
        }
    }

    HttpConnectionSlot& operator=(HttpConnectionSlot&& other) noexcept {
        if (this != &other) {
            release();
            if (other.active_.exchange(false, std::memory_order_acq_rel)) {
                limit_ = std::move(other.limit_);
                is_quic_ = other.is_quic_;
                other.is_quic_ = false;
                active_.store(true, std::memory_order_release);
            } else {
                limit_.reset();
                is_quic_ = false;
                other.limit_.reset();
                other.is_quic_ = false;
            }
        }
        return *this;
    }

    HttpConnectionSlot(const HttpConnectionSlot&) = delete;
    HttpConnectionSlot& operator=(const HttpConnectionSlot&) = delete;

    ~HttpConnectionSlot() {
        release();
    }

    //! Returns true while the slot is still held
    explicit operator bool() const noexcept {
        return active_.load(std::memory_order_acquire);
    }

    //! Releases the slot exactly once; returns true if this call released it, false if already released or empty
    /** Thread-safe and lock-free: concurrent callers on the same slot object serialize on active_.exchange()
        without mutating limit_.
    */
    inline bool release() noexcept;

    //! Single-owner release that also drops the reference to the counter immediately
    void reset() noexcept {
        release();
        limit_.reset();
        is_quic_ = false;
    }

private:
    friend class HttpConnectionLimit;

    HttpConnectionSlot(std::shared_ptr<HttpConnectionLimit> limit, bool is_quic) noexcept
        : limit_(std::move(limit)), is_quic_(is_quic), active_(true) {
    }

    std::shared_ptr<HttpConnectionLimit> limit_;
    bool is_quic_ = false;
    std::atomic<bool> active_{false};
};

//! Shared atomic connection counter for an HTTP listener and its optional paired QUIC (HTTP/3) listener
/** Always constructed via create() so shared_from_this() is guaranteed valid.

    Semantics:
    - max_connections > 0: TCP (HTTP/1.x, HTTP/2, WebSocket, SSE, dedicated) and QUIC (HTTP/3) share one
      combined active count capped atomically at max_connections.
    - max_connections == 0 (default): TCP connections are unbounded (still counted for getActiveCount()),
      while QUIC retains its own default maximum of DefaultQuicMaxConnections (10,000) QUIC sessions,
      independent of TCP connections.
    - recordRefusal() maintains a 60-second rate-limit window for refusal warnings using only a leaf mutex
      that is never held while writing the log line.
*/
class HttpConnectionLimit : public std::enable_shared_from_this<HttpConnectionLimit> {
    struct PrivateTag {};

public:
    //! Default maximum concurrent QUIC sessions when max_connections == 0
    static constexpr int64_t DefaultQuicMaxConnections = 10000;

    //! Default refusal warning rate-limit window (60 seconds in microseconds)
    static constexpr int64_t DefaultWarnIntervalUs = 60LL * 1000000LL;

    //! Result of recording an over-limit refusal
    struct RefusalLogDecision {
        //! True if the caller should emit a warning log line now (outside any controller lock)
        bool should_log = false;
        //! Number of refusals suppressed since the previous logged refusal
        int64_t suppressed = 0;
    };

    HttpConnectionLimit(PrivateTag, int64_t max_connections, int64_t warn_interval_us) noexcept
        : max_connections_(max_connections > 0 ? max_connections : 0),
          warn_interval_us_(warn_interval_us > 0 ? warn_interval_us : DefaultWarnIntervalUs) {
    }

    HttpConnectionLimit(const HttpConnectionLimit&) = delete;
    HttpConnectionLimit& operator=(const HttpConnectionLimit&) = delete;

    //! Creates a shared counter object
    static std::shared_ptr<HttpConnectionLimit> create(int64_t max_connections = 0,
            int64_t warn_interval_us = DefaultWarnIntervalUs) {
        return std::make_shared<HttpConnectionLimit>(PrivateTag{}, max_connections, warn_interval_us);
    }

    //! Returns the configured maximum connections (0 = unlimited for TCP)
    int64_t getMaxConnections() const noexcept {
        return max_connections_;
    }

    //! Returns the effective maximum connections for a QUIC listener
    int64_t getEffectiveQuicMaxConnections() const noexcept {
        return max_connections_ > 0 ? max_connections_ : DefaultQuicMaxConnections;
    }

    //! Returns the live combined count of active TCP and QUIC connections
    int64_t getActiveCount() const noexcept {
        return active_.load(std::memory_order_acquire);
    }

    //! Returns the live count of active QUIC sessions
    int64_t getQuicActiveCount() const noexcept {
        return quic_active_.load(std::memory_order_acquire);
    }

    //! Attempts to acquire a TCP connection slot; returns an empty slot if max_connections > 0 is reached
    HttpConnectionSlot tryAcquireTcp() noexcept {
        if (max_connections_ <= 0) {
            active_.fetch_add(1, std::memory_order_acq_rel);
            return HttpConnectionSlot(shared_from_this(), false);
        }
        int64_t cur = active_.load(std::memory_order_acquire);
        while (cur < max_connections_) {
            if (active_.compare_exchange_weak(cur, cur + 1, std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                return HttpConnectionSlot(shared_from_this(), false);
            }
        }
        return HttpConnectionSlot();
    }

    //! Attempts to acquire a QUIC session slot; returns an empty slot if the effective QUIC limit is reached
    HttpConnectionSlot tryAcquireQuic() noexcept {
        if (max_connections_ > 0) {
            int64_t cur = active_.load(std::memory_order_acquire);
            while (cur < max_connections_) {
                if (active_.compare_exchange_weak(cur, cur + 1, std::memory_order_acq_rel,
                        std::memory_order_acquire)) {
                    quic_active_.fetch_add(1, std::memory_order_acq_rel);
                    return HttpConnectionSlot(shared_from_this(), true);
                }
            }
            return HttpConnectionSlot();
        }
        // Default (max_connections_ == 0): QUIC keeps its own 10,000-session cap independent of TCP
        int64_t cur = quic_active_.load(std::memory_order_acquire);
        while (cur < DefaultQuicMaxConnections) {
            if (quic_active_.compare_exchange_weak(cur, cur + 1, std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                active_.fetch_add(1, std::memory_order_acq_rel);
                return HttpConnectionSlot(shared_from_this(), true);
            }
        }
        return HttpConnectionSlot();
    }

    //! Records an over-limit refusal at monotonic timestamp now_us (microseconds)
    /** Returns should_log=true on the first refusal in a window (with suppressed from the previous window),
        or should_log=false while incrementing the suppressed count within the current window.
    */
    RefusalLogDecision recordRefusal(int64_t now_us) noexcept {
        std::lock_guard<std::mutex> lg(log_mtx_);
        if (!has_logged_ || now_us < last_log_us_ || (now_us - last_log_us_) >= warn_interval_us_) {
            RefusalLogDecision d;
            d.should_log = true;
            d.suppressed = suppressed_;
            suppressed_ = 0;
            last_log_us_ = now_us;
            has_logged_ = true;
            return d;
        }
        ++suppressed_;
        return RefusalLogDecision{};
    }

private:
    friend class HttpConnectionSlot;

    void releaseOne(bool is_quic) noexcept {
        if (is_quic) {
            if (max_connections_ > 0) {
                int64_t prev_q = quic_active_.fetch_sub(1, std::memory_order_acq_rel);
                assert(prev_q > 0);
                (void)prev_q;
                int64_t prev_a = active_.fetch_sub(1, std::memory_order_acq_rel);
                assert(prev_a > 0);
                (void)prev_a;
            } else {
                int64_t prev_a = active_.fetch_sub(1, std::memory_order_acq_rel);
                assert(prev_a > 0);
                (void)prev_a;
                int64_t prev_q = quic_active_.fetch_sub(1, std::memory_order_acq_rel);
                assert(prev_q > 0);
                (void)prev_q;
            }
        } else {
            int64_t prev = active_.fetch_sub(1, std::memory_order_acq_rel);
            assert(prev > 0);
            (void)prev;
        }
    }

    const int64_t max_connections_;
    const int64_t warn_interval_us_;
    std::atomic<int64_t> active_{0};
    std::atomic<int64_t> quic_active_{0};
    std::mutex log_mtx_;
    bool has_logged_ = false;
    int64_t last_log_us_ = 0;
    int64_t suppressed_ = 0;
};

inline bool HttpConnectionSlot::release() noexcept {
    if (active_.exchange(false, std::memory_order_acq_rel)) {
        assert(limit_);
        limit_->releaseOne(is_quic_);
        return true;
    }
    return false;
}

#endif // _QORE_INTERN_HTTPCONNECTIONLIMIT_H
