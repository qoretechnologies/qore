/* -*- indent-tabs-mode: nil -*- */
/*
    Native unit test for HttpConnectionLimit and HttpConnectionSlot (qore#10346)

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

    Standalone C++ test (no libqore link required; can be run under TSan/ASan):
        g++ -std=c++20 -O1 -g -fsanitize=thread -I include -pthread \
            examples/test/cpp/http_connection_limit_test.cpp -o /tmp/hcl-tsan && /tmp/hcl-tsan
*/

#include "qore/intern/HttpConnectionLimit.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        std::exit(1); \
    } \
} while (0)

namespace {

//! Simulates a follow-up object whose constructor throws after taking ownership of a slot
struct ThrowingFollowupOwned {
    HttpConnectionSlot slot;
    explicit ThrowingFollowupOwned(HttpConnectionSlot&& s) : slot(std::move(s)) {
        throw std::runtime_error("follow-up constructor failed");
    }
};

//! Simulates a follow-up object whose constructor throws before taking ownership of a stack-local slot
struct ThrowingFollowupBeforeMove {
    ThrowingFollowupBeforeMove() {
        throw std::runtime_error("follow-up constructor failed before move");
    }
};

static void testDefaultUnboundedTcpAndQuicCap() {
    auto lim = HttpConnectionLimit::create(0);
    CHECK(lim->getMaxConnections() == 0);
    CHECK(lim->getEffectiveQuicMaxConnections() == HttpConnectionLimit::DefaultQuicMaxConnections);
    CHECK(lim->getActiveCount() == 0);
    CHECK(lim->getQuicActiveCount() == 0);

    // TCP is unbounded and accurately counted when max_connections == 0
    {
        auto t1 = lim->tryAcquireTcp();
        auto t2 = lim->tryAcquireTcp();
        auto q1 = lim->tryAcquireQuic();
        CHECK(static_cast<bool>(t1));
        CHECK(static_cast<bool>(t2));
        CHECK(static_cast<bool>(q1));
        CHECK(lim->getActiveCount() == 3);
        CHECK(lim->getQuicActiveCount() == 1);

        CHECK(t1.release());
        CHECK(!t1.release());
        CHECK(!static_cast<bool>(t1));
        CHECK(lim->getActiveCount() == 2);
        CHECK(lim->getQuicActiveCount() == 1);

        CHECK(q1.release());
        CHECK(!q1.release());
        CHECK(lim->getActiveCount() == 1);
        CHECK(lim->getQuicActiveCount() == 0);
    }
    CHECK(lim->getActiveCount() == 0);
    CHECK(lim->getQuicActiveCount() == 0);

    // Negative value passed to C++ factory clamps to 0 (unlimited TCP / 10,000 QUIC)
    auto neg = HttpConnectionLimit::create(-5);
    CHECK(neg->getMaxConnections() == 0);
    CHECK(neg->getEffectiveQuicMaxConnections() == HttpConnectionLimit::DefaultQuicMaxConnections);
}

static void testSharedCapTcpAndQuic() {
    // Cap of 2 shared across TCP and QUIC
    auto lim2 = HttpConnectionLimit::create(2);
    CHECK(lim2->getMaxConnections() == 2);
    CHECK(lim2->getEffectiveQuicMaxConnections() == 2);

    {
        auto t1 = lim2->tryAcquireTcp();
        CHECK(static_cast<bool>(t1));
        CHECK(lim2->getActiveCount() == 1);
        CHECK(lim2->getQuicActiveCount() == 0);

        auto q1 = lim2->tryAcquireQuic();
        CHECK(static_cast<bool>(q1));
        CHECK(lim2->getActiveCount() == 2);
        CHECK(lim2->getQuicActiveCount() == 1);

        // Both TCP and QUIC are refused while at cap 2
        auto t_over = lim2->tryAcquireTcp();
        auto q_over = lim2->tryAcquireQuic();
        CHECK(!static_cast<bool>(t_over));
        CHECK(!static_cast<bool>(q_over));
        CHECK(!t_over.release());
        CHECK(!q_over.release());
        CHECK(lim2->getActiveCount() == 2);
        CHECK(lim2->getQuicActiveCount() == 1);

        // Releasing the TCP slot allows another QUIC session
        CHECK(t1.release());
        CHECK(lim2->getActiveCount() == 1);
        auto q2 = lim2->tryAcquireQuic();
        CHECK(static_cast<bool>(q2));
        CHECK(lim2->getActiveCount() == 2);
        CHECK(lim2->getQuicActiveCount() == 2);

        // Releasing one QUIC slot allows a TCP connection
        CHECK(q1.release());
        CHECK(lim2->getActiveCount() == 1);
        CHECK(lim2->getQuicActiveCount() == 1);
        auto t2 = lim2->tryAcquireTcp();
        CHECK(static_cast<bool>(t2));
        CHECK(lim2->getActiveCount() == 2);
        CHECK(lim2->getQuicActiveCount() == 1);
    }
    CHECK(lim2->getActiveCount() == 0);
    CHECK(lim2->getQuicActiveCount() == 0);

    // Cap of 3 shared across TCP and QUIC
    auto lim3 = HttpConnectionLimit::create(3);
    CHECK(lim3->getMaxConnections() == 3);
    CHECK(lim3->getEffectiveQuicMaxConnections() == 3);
    {
        auto s1 = lim3->tryAcquireTcp();
        auto s2 = lim3->tryAcquireQuic();
        auto s3 = lim3->tryAcquireTcp();
        CHECK(static_cast<bool>(s1) && static_cast<bool>(s2) && static_cast<bool>(s3));
        CHECK(!static_cast<bool>(lim3->tryAcquireTcp()));
        CHECK(!static_cast<bool>(lim3->tryAcquireQuic()));
        CHECK(lim3->getActiveCount() == 3);
        CHECK(lim3->getQuicActiveCount() == 1);
    }
    CHECK(lim3->getActiveCount() == 0);
    CHECK(lim3->getQuicActiveCount() == 0);
}

static void testSlotMoveSemanticsAndExceptionRelease() {
    auto lim = HttpConnectionLimit::create(2);

    // Move constructor transfers ownership cleanly
    {
        auto s1 = lim->tryAcquireTcp();
        CHECK(lim->getActiveCount() == 1);
        HttpConnectionSlot s2(std::move(s1));
        CHECK(!static_cast<bool>(s1));
        CHECK(!s1.release());
        CHECK(static_cast<bool>(s2));
        CHECK(lim->getActiveCount() == 1);

        // Move-assigning over an active slot releases the old slot exactly once
        auto s3 = lim->tryAcquireQuic();
        CHECK(lim->getActiveCount() == 2);
        CHECK(lim->getQuicActiveCount() == 1);
        s2 = std::move(s3);
        CHECK(lim->getActiveCount() == 1);
        CHECK(lim->getQuicActiveCount() == 1);
        CHECK(!static_cast<bool>(s3));
        CHECK(static_cast<bool>(s2));

        // Self move-assignment preserves ownership
        HttpConnectionSlot* self_ptr = &s2;
        s2 = std::move(*self_ptr);
        CHECK(static_cast<bool>(s2));
        CHECK(lim->getActiveCount() == 1);
        CHECK(lim->getQuicActiveCount() == 1);

        // Moving an empty/released slot onto an active slot releases the active slot
        HttpConnectionSlot empty;
        s2 = std::move(empty);
        CHECK(!static_cast<bool>(s2));
        CHECK(lim->getActiveCount() == 0);
        CHECK(lim->getQuicActiveCount() == 0);
    }

    // Slot keeps counter alive after caller drops its shared_ptr, and reset() drops it cleanly
    std::weak_ptr<HttpConnectionLimit> weak;
    {
        HttpConnectionSlot survivor;
        {
            auto temp = HttpConnectionLimit::create(2);
            weak = temp;
            survivor = temp->tryAcquireTcp();
            CHECK(temp->getActiveCount() == 1);
        }
        CHECK(!weak.expired());
        auto pinned = weak.lock();
        CHECK(pinned && pinned->getActiveCount() == 1);
        pinned.reset();
        survivor.reset();
        CHECK(weak.expired());
    }

    // Exception thrown by the constructor of what follows: slot moved into follow-up member
    {
        bool caught = false;
        try {
            auto s = lim->tryAcquireTcp();
            CHECK(lim->getActiveCount() == 1);
            ThrowingFollowupOwned f(std::move(s));
            (void)f;
        } catch (const std::runtime_error&) {
            caught = true;
        }
        CHECK(caught);
        CHECK(lim->getActiveCount() == 0);
    }

    // Exception thrown by the constructor of what follows: slot still on caller's stack
    {
        bool caught = false;
        try {
            auto s = lim->tryAcquireQuic();
            CHECK(lim->getActiveCount() == 1);
            CHECK(lim->getQuicActiveCount() == 1);
            ThrowingFollowupBeforeMove f;
            (void)f;
        } catch (const std::runtime_error&) {
            caught = true;
        }
        CHECK(caught);
        CHECK(lim->getActiveCount() == 0);
        CHECK(lim->getQuicActiveCount() == 0);
    }
}

static void testConcurrentAcquireAndRelease() {
    constexpr int64_t Cap = 3;
    constexpr int Threads = 6;
    constexpr int Iterations = 5000;
    auto lim = HttpConnectionLimit::create(Cap);

    std::atomic<int64_t> peak_active{0};
    std::atomic<int64_t> peak_quic{0};
    std::atomic<int64_t> acquired_total{0};

    std::vector<std::thread> workers;
    workers.reserve(Threads);
    for (int t = 0; t < Threads; ++t) {
        workers.emplace_back([&, t] {
            for (int i = 0; i < Iterations; ++i) {
                HttpConnectionSlot slot = ((t + i) & 1) ? lim->tryAcquireQuic() : lim->tryAcquireTcp();
                if (slot) {
                    acquired_total.fetch_add(1, std::memory_order_relaxed);
                    int64_t a = lim->getActiveCount();
                    int64_t q = lim->getQuicActiveCount();
                    CHECK(a >= 1 && a <= Cap);
                    CHECK(q >= 0 && q <= Cap);
                    int64_t prev_a = peak_active.load(std::memory_order_relaxed);
                    while (a > prev_a && !peak_active.compare_exchange_weak(prev_a, a, std::memory_order_relaxed)) {
                    }
                    int64_t prev_q = peak_quic.load(std::memory_order_relaxed);
                    while (q > prev_q && !peak_quic.compare_exchange_weak(prev_q, q, std::memory_order_relaxed)) {
                    }
                    // Half release explicitly, half via RAII destructor
                    if ((i & 1) == 0) {
                        CHECK(slot.release());
                        CHECK(!slot.release());
                    }
                }
            }
        });
    }
    for (auto& w : workers) {
        w.join();
    }

    CHECK(acquired_total.load() > 0);
    CHECK(peak_active.load() <= Cap);
    CHECK(peak_quic.load() <= Cap);
    CHECK(lim->getActiveCount() == 0);
    CHECK(lim->getQuicActiveCount() == 0);

    // Concurrent release() calls on the SAME published slot: exactly one returns true
    constexpr int ReleaseRounds = 200;
    for (int r = 0; r < ReleaseRounds; ++r) {
        auto slot = lim->tryAcquireQuic();
        CHECK(static_cast<bool>(slot));
        CHECK(lim->getActiveCount() == 1);
        std::atomic<int> released_winners{0};
        std::atomic<bool> go{false};
        std::vector<std::thread> releasers;
        releasers.reserve(4);
        for (int t = 0; t < 4; ++t) {
            releasers.emplace_back([&] {
                while (!go.load(std::memory_order_acquire)) {
                }
                if (slot.release()) {
                    released_winners.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        go.store(true, std::memory_order_release);
        for (auto& rt : releasers) {
            rt.join();
        }
        CHECK(released_winners.load() == 1);
        CHECK(lim->getActiveCount() == 0);
        CHECK(lim->getQuicActiveCount() == 0);
    }
}

static void testRefusalRateLimitWindow() {
    constexpr int64_t WindowUs = HttpConnectionLimit::DefaultWarnIntervalUs;
    auto lim = HttpConnectionLimit::create(2);

    int64_t t0 = 1000LL * 1000000LL;
    auto d1 = lim->recordRefusal(t0);
    CHECK(d1.should_log);
    CHECK(d1.suppressed == 0);

    // Refusals within 60s window are suppressed
    for (int i = 1; i <= 5; ++i) {
        auto d = lim->recordRefusal(t0 + i * 1000000LL);
        CHECK(!d.should_log);
        CHECK(d.suppressed == 0);
    }
    auto d_just_before = lim->recordRefusal(t0 + WindowUs - 1);
    CHECK(!d_just_before.should_log);

    // At exactly t0 + 60s, logs again with suppressed count == 6
    auto d_next = lim->recordRefusal(t0 + WindowUs);
    CHECK(d_next.should_log);
    CHECK(d_next.suppressed == 6);

    // Next window with no intervening refusals reports suppressed == 0
    auto d_quiet = lim->recordRefusal(t0 + 2 * WindowUs);
    CHECK(d_quiet.should_log);
    CHECK(d_quiet.suppressed == 0);

    // Suppress 2 refusals, then simulate a backward clock jump: starts a new window cleanly
    CHECK(!lim->recordRefusal(t0 + 2 * WindowUs + 1000).should_log);
    CHECK(!lim->recordRefusal(t0 + 2 * WindowUs + 2000).should_log);
    auto d_back = lim->recordRefusal(t0);
    CHECK(d_back.should_log);
    CHECK(d_back.suppressed == 2);
}

} // namespace

int main() {
    testDefaultUnboundedTcpAndQuicCap();
    testSharedCapTcpAndQuic();
    testSlotMoveSemanticsAndExceptionRelease();
    testConcurrentAcquireAndRelease();
    testRefusalRateLimitWindow();
    std::printf("http_connection_limit_test: all checks passed\n");
    return 0;
}
