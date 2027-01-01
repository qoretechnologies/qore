/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSandboxLimits.cpp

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

// Per-call sandbox time limits: see design/sandbox-resource-limits.md

#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreSandboxLimits.h"
#include "qore/intern/QoreCancelScope.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/qore_program_private.h"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <new>
#include <pthread.h>
#include <unistd.h>
#include <vector>

#ifdef DARWIN
#include <mach/mach.h>
#include <libproc.h>
#endif

#ifdef __linux__
#include <dirent.h>
#include <cstdio>
#include <cstdlib>
#endif

#include "qore/intern/ql_thread.h"

//! the shortest interval between two checks of the CPU time of a call, in microseconds
/** Close to the end of a CPU budget, the earliest point it could run out comes ever sooner; the floor bounds the
    number of checks, and so the amount by which a call can exceed its CPU-time limit, to this interval per thread
*/
static constexpr int64 QSB_MIN_CPU_CHECK_US = 1000;

//! The shortest time between two looks at a call that only has a CPU-time limit for each period and that waited since
//! the last look
/** A call that sleeps would be looked at each time that its limit could be used up, for as long as it lives, although
    it uses nothing.  A limit that a call uses up after it waited is found at most this much later, and at the end of
    the period at the latest (see QoreSandboxBudgetTimer::nextCpuLook()).
*/
static constexpr int64 QSB_IDLE_CPU_CHECK_US = 100000;

int QoreThreadCpuClock::init() {
#if defined(HAVE_PTHREAD_GETCPUCLOCKID)
    static_assert(sizeof(clockid_t) <= sizeof(handle), "a clockid_t fits the handle");
    clockid_t cid;
    if (pthread_getcpuclockid(pthread_self(), &cid)) {
        return -1;
    }
    handle = static_cast<uint64_t>(cid);
    return 0;
#elif defined(DARWIN)
    static_assert(sizeof(mach_port_t) <= sizeof(handle), "a Mach port fits the handle");
    mach_port_t port = mach_thread_self();
    if (port == MACH_PORT_NULL) {
        return -1;
    }
    handle = port;
    return 0;
#else
    return -1;
#endif
}

namespace {
#if defined(HAVE_PTHREAD_GETCPUCLOCKID) || defined(CLOCK_THREAD_CPUTIME_ID)
int64 read_clock_ns(clockid_t cid) {
    struct timespec ts;
    if (clock_gettime(cid, &ts)) {
        return -1;
    }
    return static_cast<int64>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}
#endif

#ifdef DARWIN
int64 read_mach_thread_cpu_ns(mach_port_t port) {
    thread_basic_info_data_t info;
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    if (thread_info(port, THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count) != KERN_SUCCESS) {
        return -1;
    }
    return (static_cast<int64>(info.user_time.seconds) + info.system_time.seconds) * 1000000000LL
        + (static_cast<int64>(info.user_time.microseconds) + info.system_time.microseconds) * 1000LL;
}
#endif
}

int64 QoreThreadCpuClock::read() const {
#if defined(HAVE_PTHREAD_GETCPUCLOCKID)
    return read_clock_ns(static_cast<clockid_t>(handle));
#elif defined(DARWIN)
    return read_mach_thread_cpu_ns(static_cast<mach_port_t>(handle));
#else
    return -1;
#endif
}

int64 QoreThreadCpuClock::readCurrentThreadNs() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
    return read_clock_ns(CLOCK_THREAD_CPUTIME_ID);
#elif defined(HAVE_PTHREAD_GETCPUCLOCKID)
    clockid_t cid;
    if (pthread_getcpuclockid(pthread_self(), &cid)) {
        return -1;
    }
    return read_clock_ns(cid);
#else
    return -1;
#endif
}

void QoreThreadCpuClock::release() {
#if defined(DARWIN) && !defined(HAVE_PTHREAD_GETCPUCLOCKID)
    if (handle) {
        mach_port_deallocate(mach_task_self(), static_cast<mach_port_t>(handle));
        handle = 0;
    }
#endif
}

int qore_get_process_thread_cpu_times(QoreListNode* out, ExceptionSink* xsink) {
    assert(out);
    assert(hashdeclThreadCpuTimeInfo);
#if defined(DARWIN)
    thread_act_array_t threads = nullptr;
    mach_msg_type_number_t thread_count = 0;
    kern_return_t kr = task_threads(mach_task_self(), &threads, &thread_count);
    if (kr != KERN_SUCCESS) {
        xsink->raiseException("CPU-TIME-ERROR", "task_threads() failed (kern_return_t=%d)", static_cast<int>(kr));
        return -1;
    }
    struct MachThreadListGuard {
        thread_act_array_t list;
        mach_msg_type_number_t count;
        ~MachThreadListGuard() {
            if (list) {
                for (mach_msg_type_number_t i = 0; i < count; ++i) {
                    mach_port_deallocate(mach_task_self(), list[i]);
                }
                vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(list),
                    static_cast<vm_size_t>(count) * sizeof(thread_act_t));
            }
        }
    } guard{threads, thread_count};

    pid_t pid = getpid();
    for (mach_msg_type_number_t i = 0; i < thread_count; ++i) {
        thread_identifier_info_data_t id_info;
        mach_msg_type_number_t id_count = THREAD_IDENTIFIER_INFO_COUNT;
        if (thread_info(threads[i], THREAD_IDENTIFIER_INFO,
                reinterpret_cast<thread_info_t>(&id_info), &id_count) != KERN_SUCCESS) {
            // thread exited
            continue;
        }
        struct proc_threadinfo ti;
        int got = proc_pidinfo(pid, PROC_PIDTHREADID64INFO, id_info.thread_id, &ti, static_cast<int>(sizeof(ti)));
        if (got != static_cast<int>(sizeof(ti))) {
            // thread exited
            continue;
        }
        // pth_user_time and pth_system_time in struct proc_threadinfo are already in nanoseconds
        int64 cpu_ns = static_cast<int64>(ti.pth_user_time + ti.pth_system_time);
        size_t name_len = strnlen(ti.pth_name, sizeof(ti.pth_name));
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclThreadCpuTimeInfo, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        h->setKeyValue("tid", static_cast<int64>(id_info.thread_id), xsink);
        h->setKeyValue("name", new QoreStringNode(ti.pth_name, name_len, QCS_UTF8), xsink);
        h->setKeyValue("cpu_ns", cpu_ns, xsink);
        if (*xsink) {
            return -1;
        }
        out->push(h.release(), xsink);
        if (*xsink) {
            return -1;
        }
    }
    return 0;
#elif defined(__linux__)
    struct DirCloser {
        DIR* d;
        ~DirCloser() {
            if (d) {
                closedir(d);
            }
        }
    } dir{opendir("/proc/self/task")};
    if (!dir.d) {
        xsink->raiseException("CPU-TIME-ERROR", "cannot open /proc/self/task: %s", strerror(errno));
        return -1;
    }
    long clk_tck = sysconf(_SC_CLK_TCK);
    if (clk_tck <= 0) {
        clk_tck = 100;
    }
    int64 ns_per_tick = 1000000000LL / clk_tck;
    auto read_small_file = [](const char* path, char* buf, size_t cap) -> ssize_t {
        FILE* f = fopen(path, "re");
        if (!f) {
            return -1;
        }
        size_t n = fread(buf, 1, cap - 1, f);
        fclose(f);
        buf[n] = '\0';
        return static_cast<ssize_t>(n);
    };
    struct dirent* ent;
    while ((ent = readdir(dir.d)) != nullptr) {
        if (ent->d_name[0] < '0' || ent->d_name[0] > '9') {
            continue;
        }
        char* endp = nullptr;
        long long tid = strtoll(ent->d_name, &endp, 10);
        if (!endp || *endp != '\0') {
            continue;
        }
        char path[128];
        char buf[512];
        // Read CPU time: prefer schedstat (nanoseconds), fall back to stat (utime + stime in clock ticks)
        int64 cpu_ns = -1;
        snprintf(path, sizeof(path), "/proc/self/task/%lld/schedstat", tid);
        if (read_small_file(path, buf, sizeof(buf)) > 0) {
            char* s_end = nullptr;
            unsigned long long ns = strtoull(buf, &s_end, 10);
            if (s_end != buf) {
                cpu_ns = static_cast<int64>(ns);
            }
        }
        if (cpu_ns < 0) {
            snprintf(path, sizeof(path), "/proc/self/task/%lld/stat", tid);
            if (read_small_file(path, buf, sizeof(buf)) > 0) {
                char* rparen = strrchr(buf, ')');
                if (rparen) {
                    // Fields after ')': 1=state, 2=ppid, ..., 12=utime, 13=stime
                    const char* p = rparen + 1;
                    unsigned long long utime = 0;
                    unsigned long long stime = 0;
                    int field = 0;
                    while (*p) {
                        while (*p == ' ') {
                            ++p;
                        }
                        if (!*p) {
                            break;
                        }
                        ++field;
                        const char* start = p;
                        while (*p && *p != ' ' && *p != '\n') {
                            ++p;
                        }
                        if (field == 12) {
                            utime = strtoull(start, nullptr, 10);
                        } else if (field == 13) {
                            stime = strtoull(start, nullptr, 10);
                            cpu_ns = static_cast<int64>(utime + stime) * ns_per_tick;
                            break;
                        }
                    }
                }
            }
        }
        if (cpu_ns < 0) {
            // thread exited
            continue;
        }
        snprintf(path, sizeof(path), "/proc/self/task/%lld/comm", tid);
        ssize_t nlen = read_small_file(path, buf, sizeof(buf));
        if (nlen < 0) {
            // thread exited
            continue;
        }
        while (nlen > 0 && (buf[nlen - 1] == '\n' || buf[nlen - 1] == '\r')) {
            --nlen;
        }
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclThreadCpuTimeInfo, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        h->setKeyValue("tid", static_cast<int64>(tid), xsink);
        h->setKeyValue("name", new QoreStringNode(buf, static_cast<size_t>(nlen), QCS_UTF8), xsink);
        h->setKeyValue("cpu_ns", cpu_ns, xsink);
        if (*xsink) {
            return -1;
        }
        out->push(h.release(), xsink);
        if (*xsink) {
            return -1;
        }
    }
    return 0;
#else
    xsink->raiseException("UNSUPPORTED-OPERATION-ERROR",
        "get_process_thread_cpu_times() is not supported on this platform");
    return -1;
#endif
}

//! Attaches and detaches the threads of timed call budgets with the process-wide watchdog (QoreWatchdog)
/** The watchdog handles a budget's events: a wall-time deadline, or the earliest point at which the CPU time of a call
    could be used up (the remaining CPU time divided by the number of its threads).  At a CPU check it measures the CPU
    time of the call's threads and either expires the budget or schedules the next check (see
    QoreSandboxCallBudget::onEvent()).  Everything here is done with the watchdog lock held, which is a leaf: expiry
    sets the threads' bits in QoreSandboxCallBudget::fireEvent(), after the lock has been released.
*/
class DLLLOCAL QoreSandboxBudgetTimer {
public:
    //! the result of attaching a thread
    enum AttachResult {
        //! attached
        ATTACHED = 0,
        //! no memory, or the watchdog thread cannot be started
        NO_RESOURCES = -1,
        //! the platform has no thread CPU clock
        NO_CPU_CLOCK = -2,
    };

    //! Attaches the current thread to a timed budget and schedules the budget's next event
    /** @param first true for the thread that starts the call, whose budget is not scheduled yet
    */
    static AttachResult attach(QoreSandboxCallBudget* budget, int tid, bool first) {
        assert(budget->isTimed());
        AutoLocker al(qore_watchdog.lck);
        if (qore_watchdog.ensureStartedLocked()) {
            return NO_RESOURCES;
        }
        for (auto& a : budget->attachments) {
            if (a.tid == tid) {
                // the thread already runs the call; it is counted once
                ++a.count;
                return ATTACHED;
            }
        }
        // read before the thread's CPU time, so that a period never starts later than what is counted in it
        const int64 now = q_get_monotonic_us();
        QoreSandboxCallBudget::Attachment a{tid, 1, QoreThreadCpuClock(), 0};
        if (budget->limits.hasCpuLimit()) {
            if (a.clock.init()) {
                return NO_CPU_CLOCK;
            }
            a.baseline_ns = a.clock.read();
            if (a.baseline_ns < 0) {
                a.clock.release();
                return NO_CPU_CLOCK;
            }
        }
        try {
            budget->attachments.push_back(a);
        } catch (std::bad_alloc&) {
            a.clock.release();
            return NO_RESOURCES;
        }
        // the first thread of a call: its next event can be computed without measuring (it has used nothing yet);
        // a thread joining a call with a CPU limit makes the CPU time run out sooner: check at once
        QoreSandboxCallBudget::CpuLook& look = budget->last_look;
        if (look.max_threads < budget->attachments.size()) {
            look.max_threads = budget->attachments.size();
        }
        look.joined = true;
        int64 next;
        if (first) {
            if (budget->limits.hasCpuLimit()) {
                budget->entry_tid = tid;
                budget->period_start_us = now;
            }
            next = nextEvent(budget, now, 0);
        } else if (budget->limits.hasCpuLimit() && !budget->isExpired()) {
            next = now;
        } else {
            // the call's events do not change
            return ATTACHED;
        }
        if (qore_watchdog.scheduleLocked(budget, next)) {
            budget->attachments.back().clock.release();
            budget->attachments.pop_back();
            return NO_RESOURCES;
        }
        if (first && budget->limits.hasCpuLimit()) {
            linkCpuCall(budget);
        }
        return ATTACHED;
    }

    //! Detaches the current thread from a timed budget; its CPU time is added to the budget's total
    static void detach(QoreSandboxCallBudget* budget, int tid) {
        AutoLocker al(qore_watchdog.lck);
        for (auto i = budget->attachments.begin(), e = budget->attachments.end(); i != e; ++i) {
            if (i->tid != tid) {
                continue;
            }
            if (--i->count) {
                return;
            }
            if (budget->limits.hasCpuLimit()) {
                int64 now = i->clock.read();
                if (now > i->baseline_ns) {
                    budget->cpu_used_ns += now - i->baseline_ns;
                }
                i->clock.release();
            }
            budget->attachments.erase(i);
            return;
        }
        assert(false);
    }

#ifdef DEBUG
    //! Returns the CPU time in nanoseconds that the threads of a budget have used (debug builds, for tests)
    DLLLOCAL static int64 dbgMeasure(const QoreSandboxCallBudget* budget) {
        AutoLocker al(qore_watchdog.lck);
        return measure(budget);
    }

    //! Moves the start of the present period of a budget back (debug builds, for tests)
    DLLLOCAL static void dbgAgePeriod(QoreSandboxCallBudget* budget, int64 ms) {
        AutoLocker al(qore_watchdog.lck);
        budget->period_start_us -= ms * 1000;
    }

    //! Lets the present period of a budget end after the given time (debug builds, for tests)
    DLLLOCAL static void dbgEndPeriodIn(QoreSandboxCallBudget* budget, int64 ms) {
        AutoLocker al(qore_watchdog.lck);
        budget->period_start_us = q_get_monotonic_us() + (ms - budget->limits.cpu_period_ms) * 1000;
    }

    //! the number of looks at the CPU time of a call
    static std::atomic<int64> dbg_looks;
#endif

    //! Removes a budget whose last reference is gone from the event map
    static void unschedule(QoreSandboxCallBudget* budget) {
        AutoLocker al(qore_watchdog.lck);
        qore_watchdog.unscheduleLocked(budget);
        assert(budget->attachments.empty());
        if (budget->in_cpu_calls) {
            unlinkCpuCall(budget);
        }
    }

    //! Returns the CPU time of the running calls into a sandbox (a plain manager) with a CPU-time limit
    /** The clocks are read with the watchdog lock held, under which threads attach and detach: no clock of a thread
        that has ended is read.  Nothing is allocated under the lock
    */
    static void getCallCpuTimes(const QoreSandboxManager& sm, std::vector<QoreSandboxCallCpuTime>& out) {
        const QoreSandboxMemoryAccount* account = sm.getMemoryAccount();
        const size_t start = out.size();
        while (true) {
            size_t count;
            {
                AutoLocker al(qore_watchdog.lck);
                count = account->cpu_call_count;
                if (out.capacity() - start >= count) {
                    for (const QoreSandboxCallBudget* b = account->cpu_calls; b; b = b->cpu_calls_next) {
                        int alive;
                        int64 used = measure(b, &alive);
                        // a call that was ended before a fork(), whose threads only exist in the parent
                        if (!alive && !b->attachments.empty()) {
                            continue;
                        }
                        int64 period = b->limits.cpu_period_limit_ms > 0
                            ? std::max<int64>(used - b->period_start_used_ns, 0) : -1;
                        out.push_back({b->entry_tid, alive, used, period});
                    }
                    return;
                }
            }
            // room for calls that start meanwhile
            out.reserve(start + count + count / 4 + 16);
        }
    }

    //! Continues the measurement of a call in a child created with fork(); the watchdog lock must be held
    /** The clock of a thread is found by the thread's system ID, which is another one in the child, also for the
        forking thread: that thread gets its own clock, and the other threads do not exist any more.  The handles of
        the parent's clocks are not released, as they are not the child's
    */
    static void afterFork(QoreSandboxCallBudget* budget, int tid) {
        budget->cpu_used_ns = budget->fork_used_ns;
        auto& attached = budget->attachments;
        const bool running = !attached.empty();
        attached.erase(std::remove_if(attached.begin(), attached.end(),
            [tid](const QoreSandboxCallBudget::Attachment& a) { return a.tid != tid; }), attached.end());
        if (attached.empty()) {
            // a call that only threads of the parent ran is no running call here
            if (running && budget->in_cpu_calls) {
                unlinkCpuCall(budget);
            }
            return;
        }
        QoreSandboxCallBudget::Attachment& a = attached.front();
        a.clock = QoreThreadCpuClock();
        a.baseline_ns = a.clock.init() ? -1 : a.clock.read();
        if (a.baseline_ns < 0) {
            // the limit cannot be enforced any more: the call is ended at the next look
            budget->cpu_used_ns = INT64_MAX / 4;
        }
        budget->last_look.joined = true;
    }

    //! Returns the CPU time in nanoseconds that the budget's threads have used; the watchdog lock must be held
    /** @param alive if not nullptr, set to the number of threads whose clock could be read
    */
    static int64 measure(const QoreSandboxCallBudget* budget, int* alive = nullptr) {
        int64 used = budget->cpu_used_ns;
        int count = 0;
        for (const auto& a : budget->attachments) {
            int64 now = a.clock.read();
            // a thread that has ended without detaching counts nothing more
            if (now >= 0) {
                ++count;
            }
            if (now > a.baseline_ns) {
                used += now - a.baseline_ns;
            }
        }
        if (alive) {
            *alive = count;
        }
        return used;
    }

    //! Returns the time of the next look at the CPU time of a call
    /** The look is at the earliest point at which a limit could be used up; a call that waited is looked at less often.
        With a limit for each period, it is never after the end of the present period: at a later look, the CPU time
        could belong to two periods, and a call that waits, works at the end of its period and waits again could use
        nearly twice its limit in each period (see isPeriodUsedUp())

        @param limits the limits of the call, at least one of which is a CPU-time limit
        @param threads the number of threads that run the call
        @param now the current monotonic time
        @param used the CPU time in nanoseconds that the call used
        @param period_start_us the start of the present period
        @param period_used the CPU time in nanoseconds that the call used in the present period
        @param idle true if the call waited since the last look: it used less than 1% of the time
    */
    static int64 nextCpuLook(const QoreSandboxCallLimits& limits, size_t threads, int64 now, int64 used,
            int64 period_start_us, int64 period_used, bool idle) {
        const bool period = limits.cpu_period_limit_ms > 0;
        int64 remaining_ns = limits.cpu_time_ms > 0 ? limits.cpu_time_ms * 1000000LL - used : INT64_MAX;
        if (period) {
            remaining_ns = std::min<int64>(remaining_ns, limits.cpu_period_limit_ms * 1000000LL - period_used);
        }
        int64 interval = std::max<int64>(remaining_ns / 1000 / static_cast<int64>(threads), QSB_MIN_CPU_CHECK_US);
        if (idle && limits.cpu_time_ms <= 0) {
            interval = std::max<int64>(interval, QSB_IDLE_CPU_CHECK_US);
        }
        return period ? std::min<int64>(now + interval, period_start_us + limits.cpu_period_ms * 1000) : now + interval;
    }

    //! Returns the time of the budget's next event, or 0 if it has none; the watchdog lock must be held
    /** This is the end of its wall-clock time or the next look at its CPU time (see nextCpuLook())

        @param now the current monotonic time
        @param used the CPU time used by the budget's threads in nanoseconds
    */
    static int64 nextEvent(const QoreSandboxCallBudget* budget, int64 now, int64 used) {
        const QoreSandboxCallLimits& limits = budget->limits;
        int64 next = limits.wall_time_ms > 0 ? budget->deadline_us : 0;
        if (limits.hasCpuLimit() && !budget->attachments.empty()) {
            const QoreSandboxCallBudget::CpuLook& look = budget->last_look;
            int64 check = nextCpuLook(limits, budget->attachments.size(), now, used, budget->period_start_us,
                used - budget->period_start_used_ns, !look.joined
                    && (used - look.used_ns) / 10 < now - look.time_us);
            if (!next || check < next) {
                next = check;
            }
        }
        return next;
    }

    //! Looks at the CPU time of a call with a CPU-time limit; the watchdog lock must be held
    /** @param next set to the time of the budget's next event if no limit is used up

        @return the limit that is used up (@ref QSB_LIMIT_CPU_TIME or @ref QSB_LIMIT_CPU_PERIOD), or 0
    */
    static unsigned lookAtCpu(QoreSandboxCallBudget* budget, int64& next) {
#ifdef DEBUG
        dbg_looks.fetch_add(1, std::memory_order_relaxed);
#endif
        // the time is read on both sides of the clocks: a period starts before and ends after what is counted in it
        const int64 before = q_get_monotonic_us();
        const int64 used = measure(budget);
        const int64 after = q_get_monotonic_us();
        if (budget->limits.cpu_time_ms > 0 && used >= budget->limits.cpu_time_ms * 1000000LL) {
            return QSB_LIMIT_CPU_TIME;
        }
        if (budget->limits.cpu_period_limit_ms > 0) {
            const int64 elapsed = after - budget->period_start_us;
            if (isPeriodUsedUp(budget->limits, budget->last_look.max_threads, used - budget->period_start_used_ns,
                elapsed)) {
                return QSB_LIMIT_CPU_PERIOD;
            }
            if (elapsed >= budget->limits.cpu_period_ms * 1000) {
                budget->period_start_us = before;
                budget->period_start_used_ns = used;
            }
        }
        QoreSandboxCallBudget::CpuLook& look = budget->last_look;
        next = nextEvent(budget, after, used);
        look.time_us = after;
        look.used_ns = used;
        look.max_threads = budget->attachments.size();
        look.joined = false;
        return 0;
    }

    //! Returns true if a call has used up its CPU time for the present period
    /** The look can be late (a busy host, a suspended process): the CPU time can then belong to more than one period,
        and the limit is used up only if it was in one of them for certain

        @param limits the limits of the call
        @param max_threads the most threads that ran the call at once since the last look
        @param used the CPU time in nanoseconds since the period started
        @param elapsed the time in microseconds since the period started
    */
    static bool isPeriodUsedUp(const QoreSandboxCallLimits& limits, size_t max_threads, int64 used, int64 elapsed) {
        const int64 limit = limits.cpu_period_limit_ms * 1000000LL;
        const int64 period = limits.cpu_period_ms * 1000;
        if (elapsed < period) {
            return used >= limit;
        }
        if (used <= limit) {
            return false;
        }
        // no more than this was used after the end of the period: the time since then in each thread
        const int64 threads = std::max<int64>(static_cast<int64>(max_threads), 1);
        if ((elapsed - period) * 1000 < (used - limit) / threads) {
            return true;
        }
        // more than the limit in each of the periods, of which the last one is not over
        return used / (elapsed / period + 1) > limit;
    }

private:
    //! Adds a budget to the measured calls of its sandbox; the watchdog lock must be held
    static void linkCpuCall(QoreSandboxCallBudget* budget) {
        assert(!budget->in_cpu_calls);
        QoreSandboxMemoryAccount* account = budget->manager->getMemoryAccount();
        budget->cpu_calls_next = account->cpu_calls;
        if (account->cpu_calls) {
            account->cpu_calls->cpu_calls_prev = budget;
        }
        account->cpu_calls = budget;
        ++account->cpu_call_count;
        budget->in_cpu_calls = true;
    }

    //! Removes a budget from the measured calls of its sandbox; the watchdog lock must be held
    static void unlinkCpuCall(QoreSandboxCallBudget* budget) {
        QoreSandboxMemoryAccount* account = budget->manager->getMemoryAccount();
        assert(account->cpu_call_count);
        if (budget->cpu_calls_prev) {
            budget->cpu_calls_prev->cpu_calls_next = budget->cpu_calls_next;
        } else {
            assert(account->cpu_calls == budget);
            account->cpu_calls = budget->cpu_calls_next;
        }
        if (budget->cpu_calls_next) {
            budget->cpu_calls_next->cpu_calls_prev = budget->cpu_calls_prev;
        }
        --account->cpu_call_count;
        budget->in_cpu_calls = false;
    }
};

#ifdef DEBUG
std::atomic<int64> QoreSandboxBudgetTimer::dbg_looks{0};
#endif

int64 QoreSandboxCallBudget::onEvent(int64 now) {
    unsigned kind = 0;
    if (expired.load(std::memory_order_relaxed)) {
        // the end of the time of the call's cleanups: the waits of the budget's threads end (see cleanupTimeLeft());
        // the limit that expired the budget stays
        kind = expired_kind;
    } else if (limits.wall_time_ms > 0 && deadline_us <= now) {
        kind = QSB_LIMIT_WALL_TIME;
    } else if (limits.hasCpuLimit()) {
        int64 next;
        kind = QoreSandboxBudgetTimer::lookAtCpu(this, next);
        if (!kind) {
            // not used up: look again at the earliest point it could be
            return next;
        }
    }
    if (!kind) {
        return 0;
    }
    // the TIDs are copied before the lock is released, since the threads detach under it; allocated before anything
    // is changed: without memory the budget is handled again in the next iteration
    assert(fire_tids.empty());
    fire_tids.reserve(attachments.size());
    for (const auto& a : attachments) {
        fire_tids.push_back(a.tid);
    }
    // written once: a thread that sees the flag reads the limit without the lock
    if (!expired.load(std::memory_order_relaxed)) {
        expired_kind = kind;
        // a thread that attaches from now on sees the flag (see QoreSandboxBudgetStack::attach())
        expired.store(true, std::memory_order_release);
    }
    return 0;
}

void QoreSandboxCallBudget::beforeFork() {
    if (limits.hasCpuLimit()) {
        fork_used_ns = QoreSandboxBudgetTimer::measure(this);
    }
}

void QoreSandboxCallBudget::afterFork(int tid) {
    if (limits.hasCpuLimit()) {
        QoreSandboxBudgetTimer::afterFork(this, tid);
    }
}

void QoreSandboxCallBudget::fireEvent() {
    // the expired flag is set before the bits: a thread that clears its bit under the thread list lock checks its
    // budgets under the same lock (see QoreThreadList::clearSandboxLimit())
    thread_list.requestSandboxLimit(fire_tids);
    fire_tids.clear();
}

bool QoreSandboxCallBudget::cleanupTimeLeft() {
    assert(isExpired());
    if (lost_kinds) {
        return false;
    }
    int64 end = cleanup_deadline_us.load(std::memory_order_acquire);
    if (!end) {
        AutoLocker al(qore_watchdog.lck);
        end = cleanup_deadline_us.load(std::memory_order_relaxed);
        if (!end) {
            end = q_get_monotonic_us() + QORE_SANDBOX_CLEANUP_TIME_US;
            // without the event that ends a wait of a cleanup, the cleanup gets no time
            if (qore_watchdog.ensureStartedLocked() || qore_watchdog.scheduleLocked(this, end)) {
                return false;
            }
            cleanup_deadline_us.store(end, std::memory_order_release);
        }
    }
    return q_get_monotonic_us() < end;
}

int64 QoreSandboxCallBudget::remainingTimeUs() const {
    if (lost_kinds & (QSB_LIMIT_WALL_TIME | QSB_LIMIT_CPU_TIME | QSB_LIMIT_CPU_PERIOD)) {
        return 0;
    }
    if (!isTimed()) {
        return -1;
    }
    if (isOver()) {
        return 0;
    }
    int64 rem = -1;
    if (limits.wall_time_ms > 0) {
        int64 now = q_get_monotonic_us();
        rem = deadline_us > now ? deadline_us - now : 0;
    }
    // the limit for each period is no end of the call's time: it starts again with the next period
    if (limits.cpu_time_ms > 0) {
        int64 used_ns;
        {
            AutoLocker al(qore_watchdog.lck);
            used_ns = QoreSandboxBudgetTimer::measure(this);
        }
        int64 limit_ns = limits.cpu_time_ms * 1000000LL;
        int64 cpu_rem = limit_ns > used_ns ? (limit_ns - used_ns) / 1000 : 0;
        if (rem < 0 || cpu_rem < rem) {
            rem = cpu_rem;
        }
    }
    return rem;
}

QoreSandboxCallBudget* qore_sandbox_lost_budget(unsigned kinds) {
    assert(kinds && !(kinds & ~QSB_LIMIT_ALL));
    // one for each combination of limits; never freed: they are referenced like any other budget, and their counts
    // never drop to zero
    struct LostBudgets {
        QoreSandboxCallBudget* budgets[QSB_LIMIT_ALL];
        LostBudgets() {
            for (unsigned i = 0; i < QSB_LIMIT_ALL; ++i) {
                budgets[i] = new QoreSandboxCallBudget(i + 1);
            }
        }
    };
    static LostBudgets lost;
    return lost.budgets[kinds - 1];
}

#ifdef DEBUG
//! the number of budget recordings that fail as if no memory could be allocated; see qore_sandbox_dbg_fail_budget()
static std::atomic<int> sandbox_dbg_fail_budgets{0};

int64 qore_sandbox_dbg_measure_cpu(const QoreSandboxCallBudget* budget) {
    return QoreSandboxBudgetTimer::dbgMeasure(budget);
}

void qore_sandbox_dbg_age_cpu_period(QoreSandboxCallBudget* budget, int64 ms) {
    QoreSandboxBudgetTimer::dbgAgePeriod(budget, ms);
}

bool qore_sandbox_dbg_cpu_period_used_up(int64 limit_ms, int64 period_ms, int64 threads, int64 used_us,
    int64 elapsed_us) {
    QoreSandboxCallLimits limits;
    limits.cpu_period_limit_ms = limit_ms;
    limits.cpu_period_ms = period_ms;
    return QoreSandboxBudgetTimer::isPeriodUsedUp(limits, static_cast<size_t>(threads), used_us * 1000, elapsed_us);
}

void qore_sandbox_dbg_end_cpu_period_in(QoreSandboxCallBudget* budget, int64 ms) {
    QoreSandboxBudgetTimer::dbgEndPeriodIn(budget, ms);
}

int64 qore_sandbox_dbg_cpu_next_look(int64 limit_ms, int64 period_ms, int64 threads, int64 used_us, int64 elapsed_us,
    bool idle) {
    QoreSandboxCallLimits limits;
    limits.cpu_period_limit_ms = limit_ms;
    limits.cpu_period_ms = period_ms;
    return QoreSandboxBudgetTimer::nextCpuLook(limits, static_cast<size_t>(threads), elapsed_us, used_us * 1000, 0,
        used_us * 1000, idle) - elapsed_us;
}

int64 qore_sandbox_dbg_cpu_looks() {
    return QoreSandboxBudgetTimer::dbg_looks.load(std::memory_order_relaxed);
}

void qore_sandbox_dbg_fail_next_budgets(int count) {
    sandbox_dbg_fail_budgets.store(count > 0 ? count : 0);
}

static std::atomic<int> dbg_fail_lookups{0};

void qore_sandbox_dbg_fail_next_lookups(int count) {
    dbg_fail_lookups.store(count, std::memory_order_relaxed);
}

static thread_local int dbg_end_rests = 0;

void qore_sandbox_dbg_end_next_rests(int count) {
    dbg_end_rests = count;
}

bool qore_sandbox_dbg_ends_rest() {
    if (dbg_end_rests <= 0) {
        return false;
    }
    --dbg_end_rests;
    return true;
}

void qore_sandbox_dbg_check_lookup() {
    int n = dbg_fail_lookups.load(std::memory_order_relaxed);
    while (n > 0) {
        if (dbg_fail_lookups.compare_exchange_weak(n, n - 1, std::memory_order_relaxed)) {
            throw std::bad_alloc();
        }
    }
}

//! Returns true if a budget recording must fail (debug builds, for tests)
static bool qore_sandbox_dbg_fail_budget() {
    int count = sandbox_dbg_fail_budgets.load();
    while (count > 0) {
        if (sandbox_dbg_fail_budgets.compare_exchange_weak(count, count - 1)) {
            return true;
        }
    }
    return false;
}
#endif

void qore_sandbox_watchdog_stop() {
    qore_watchdog.stop();
}

void qore_sandbox_watchdog_after_fork() {
    qore_watchdog.afterFork();
    // a request for the forking thread that was won but not published before the fork
    qore_cancel_after_fork();
}

static std::atomic<uint64_t> qore_sandbox_next_budget_id{1};

QoreSandboxCallLimits::QoreSandboxCallLimits(const QoreSandboxManager& sm) : wall_time_ms(sm.getWallTimeLimit()),
        cpu_time_ms(sm.getCPUTimeLimit()), stack_bytes(sm.getMaxStackSize()), memory_bytes(sm.getMemoryLimit()) {
    sm.getCPUPeriodLimit(cpu_period_limit_ms, cpu_period_ms);
}

// sets cap to limit if limit is tighter (0 = no limit)
static void qore_sandbox_tighten_cap(int64& cap, int64 limit) {
    if (limit > 0 && (cap <= 0 || limit < cap)) {
        cap = limit;
    }
}

void QoreSandboxCallLimits::tighten(const QoreSandboxCallLimits& other) {
    qore_sandbox_tighten_cap(wall_time_ms, other.wall_time_ms);
    qore_sandbox_tighten_cap(cpu_time_ms, other.cpu_time_ms);
    tightenCpuPeriod(other.cpu_period_limit_ms, other.cpu_period_ms);
    qore_sandbox_tighten_cap(stack_bytes, other.stack_bytes);
    qore_sandbox_tighten_cap(memory_bytes, other.memory_bytes);
}

void QoreSandboxCallLimits::tightenCpuPeriod(int64 limit_ms, int64 period_ms) {
    if (limit_ms <= 0) {
        return;
    }
    qore_sandbox_tighten_cap(cpu_period_limit_ms, limit_ms);
    if (cpu_period_ms < period_ms) {
        cpu_period_ms = period_ms;
    }
}

void qore_sandbox_get_call_cpu_times(const QoreSandboxManager& sm, std::vector<QoreSandboxCallCpuTime>& out) {
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        for (const QoreSandboxManager* member : *members) {
            QoreSandboxBudgetTimer::getCallCpuTimes(*member, out);
        }
        return;
    }
    QoreSandboxBudgetTimer::getCallCpuTimes(sm, out);
}

QoreSandboxCallBudget::QoreSandboxCallBudget(QoreSandboxManager* manager, const QoreSandboxCallLimits& limits,
        QoreSandboxCharge* charge) : manager(manager), limits(limits), charge(charge),
        deadline_us(limits.wall_time_ms > 0 ? q_get_monotonic_us() + limits.wall_time_ms * 1000 : 0),
        id(qore_sandbox_next_budget_id.fetch_add(1, std::memory_order_relaxed)) {
    assert(manager);
    assert(limits.kinds() || charge);
    manager->ref();
}

QoreSandboxCallBudget::QoreSandboxCallBudget(unsigned kinds) : manager(nullptr), charge(nullptr), deadline_us(0),
        expired(true), id(qore_sandbox_next_budget_id.fetch_add(1, std::memory_order_relaxed)), lost_kinds(kinds) {
    assert(kinds);
}

QoreSandboxCallBudget::~QoreSandboxCallBudget() {
    assert(attachments.empty());
    if (QoreSandboxCallBudget* cb = cleanup_budget.load(std::memory_order_relaxed)) {
        cb->deref();
    }
    if (QoreSandboxCallBudget* by = used_up_by.load(std::memory_order_relaxed)) {
        by->deref();
    }
    if (charge) {
        charge->unhold();
    }
    if (manager) {
        manager->deref(nullptr);
    }
}

void QoreSandboxCallBudget::setUsedUpBy(QoreSandboxCallBudget* other) {
    // no chain and no cycle: the other budget has a time limit, or is a cleanup budget, and never has such a reference
    if (!isTimed() && !is_cleanup && other != this && (other->isTimed() || other->is_cleanup)) {
        other->ref();
        QoreSandboxCallBudget* expected = nullptr;
        if (!used_up_by.compare_exchange_strong(expected, other, std::memory_order_acq_rel,
                std::memory_order_acquire)) {
            // another thread of the same deletion was first
            other->deref();
        }
    }
    setUsedUp(other->expired_kind);
}

QoreSandboxCallBudget* QoreSandboxCallBudget::getOrCreateCleanupBudget(bool* created) const {
    if (created) {
        *created = false;
    }
    if (is_cleanup || lost_kinds || !manager || !manager->getUncontrolledApiPolicy()) {
        return nullptr;
    }
    // no time limit: the limit for each period is one as well
    if (!isTimed()) {
        QoreSandboxCallBudget* by = used_up_by.load(std::memory_order_acquire);
        return !by || by->is_cleanup ? by : by->getOrCreateCleanupBudget(created);
    }
    if (QoreSandboxCallBudget* existing = cleanup_budget.load(std::memory_order_acquire)) {
        return existing;
    }
    QoreSandboxCallBudget* fresh = new (std::nothrow) QoreSandboxCallBudget(manager, limits, nullptr);
    if (!fresh) {
        cleanup_alloc_failed.store(true, std::memory_order_release);
        return nullptr;
    }
    fresh->is_cleanup = true;
    QoreSandboxCallBudget* expected = nullptr;
    if (cleanup_budget.compare_exchange_strong(expected, fresh, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        if (created) {
            *created = true;
        }
        return fresh;
    }
    fresh->deref();
    return expected;
}

bool QoreSandboxCallBudget::tryRef() {
    int count = refs.load(std::memory_order_relaxed);
    while (count > 0) {
        if (refs.compare_exchange_weak(count, count + 1, std::memory_order_acquire, std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

void QoreSandboxCallBudget::deref() {
    if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        // the watchdog acts only on budgets it could reference, so after this nothing refers to the budget
        QoreSandboxBudgetTimer::unschedule(this);
        delete this;
    }
}

void qore_sandbox_budgets_deref(QoreSandboxBudgetList& budgets) {
    for (QoreSandboxCallBudget* budget : budgets) {
        budget->deref();
    }
    budgets.clear();
}

QoreSandboxBudgetStack::~QoreSandboxBudgetStack() {
    // every helper that attached a frame or a floor removes it before the thread's data is destroyed
    assert(frames.empty());
    assert(charge_floors.empty());
    for (Frame& frame : frames) {
        frame.budget->deref();
    }
}

bool QoreSandboxBudgetStack::hasBudgetFor(const QoreSandboxManager* sm) const {
    for (const Frame& frame : frames) {
        if (frame.budget->manager == sm) {
            return true;
        }
    }
    return false;
}

std::atomic<int> qore_sandbox_refused_threads{0};

std::atomic<int> qore_sandbox_isolations{0};

QoreSandboxIsolation::QoreSandboxIsolation(QoreSandboxManager* callers, QoreSandboxIsolation* outer)
        : callers(callers), outer(outer) {
    qore_sandbox_isolations.fetch_add(1, std::memory_order_relaxed);
    if (callers) {
        callers->ref();
    }
    if (outer) {
        outer->ref();
    }
}

QoreSandboxIsolation* QoreSandboxIsolation::join(QoreSandboxIsolation* captured, QoreSandboxIsolation* current) {
    assert(captured && current);
    QoreSandboxIsolation* rv = new QoreSandboxIsolation(nullptr, captured);
    rv->joined = current;
    current->ref();
    return rv;
}

QoreSandboxIsolation::~QoreSandboxIsolation() {
    qore_sandbox_isolations.fetch_sub(1, std::memory_order_relaxed);
    if (joined) {
        joined->deref();
    }
    if (callers) {
        callers->deref(nullptr);
    }
    for (QoreSandboxManager* sm : creators) {
        sm->deref(nullptr);
    }
    if (outer) {
        outer->deref();
    }
}

void QoreSandboxIsolation::addCreator(QoreSandboxManager* sm) {
    creators.push_back(sm);
    sm->ref();
}

const std::string* QoreSandboxIsolation::callerDomain() const {
    for (const QoreSandboxIsolation* level = this; level; level = level->outer) {
        if (!level->callers) {
            if (level->joined) {
                if (const std::string* domain = level->joined->callerDomain()) {
                    return domain;
                }
            }
            continue;
        }
        if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(level->callers)) {
            // the domain that the callers' sandboxes with a domain have; the sandboxes of different tenants govern code
            // together when one tenant calls code or an object of another tenant's, and such a caller belongs to
            // neither: it is mixed, never one of their domains nor that of an outer level (fails closed)
            const std::string* rv = nullptr;
            for (const QoreSandboxManager* sm : *members) {
                const std::string* domain = QoreSandboxComposition::governingIsolationDomain(sm);
                if (!domain) {
                    continue;
                }
                if (qore_isolation_domain_is_mixed(*domain) || (rv && *rv != *domain)) {
                    return &QoreSandboxComposition::MixedIsolationDomain;
                }
                if (!rv) {
                    rv = domain;
                }
            }
            if (rv) {
                return rv;
            }
        } else if (const std::string* domain = QoreSandboxComposition::governingIsolationDomain(level->callers)) {
            return domain;
        }
    }
    return nullptr;
}

const std::string* QoreSandboxIsolation::refuses(const QoreSandboxManager* member) const {
    for (const QoreSandboxIsolation* level = this; level; level = level->outer) {
        if (const std::string* domain = level->levelRefuses(member)) {
            return domain;
        }
        // a continuation that runs inline inside another build: that build's isolation holds as well
        if (level->joined) {
            if (const std::string* domain = level->joined->refuses(member)) {
                return domain;
            }
        }
    }
    return nullptr;
}

const std::string* QoreSandboxIsolation::levelRefuses(const QoreSandboxManager* member) const {
    // a build that the outer build's own code entered restricts nothing itself
    if (!callers) {
        return nullptr;
    }
    const std::string* domain = QoreSandboxComposition::governingIsolationDomain(member);
    // a sandbox without a domain belongs to no tenant
    if (!domain) {
        return nullptr;
    }
    // a mixed sandbox (a copy of a composite of the sandboxes of different tenants) belongs to no tenant: only the
    // build's own code below
    const bool member_mixed = qore_isolation_domain_is_mixed(*domain);
    // the caller's domains: a caller without one isolates nothing
    const std::string* caller_domain = nullptr;
    // true if the caller's sandboxes have more than one domain, or a mixed one
    bool mixed = false;
    // true if a sandbox of the caller is the member or has its domain
    bool same = false;
    auto visit = [&] (const QoreSandboxManager* sm) {
        if (sm == member) {
            same = true;
        }
        const std::string* d = QoreSandboxComposition::governingIsolationDomain(sm);
        if (!d) {
            return;
        }
        if (qore_isolation_domain_is_mixed(*d)) {
            mixed = true;
        }
        if (!caller_domain) {
            caller_domain = d;
        } else if (*caller_domain != *d) {
            mixed = true;
        }
        if (!member_mixed && *d == *domain) {
            same = true;
        }
    };
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(callers)) {
        for (const QoreSandboxManager* sm : *members) {
            visit(sm);
        }
    } else {
        visit(callers);
    }
    if (!caller_domain) {
        return nullptr;
    }
    // the sandboxes of different tenants govern the caller together when one tenant calls code or an object of
    // another tenant's: the build serves both, so the code of neither runs in it, only the build's own code (fails
    // closed)
    if (same && !mixed && !member_mixed) {
        return nullptr;
    }
    // the build's own code
    for (const QoreSandboxManager* sm : creators) {
        if (sm == member) {
            return nullptr;
        }
        if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
            for (const QoreSandboxManager* m : *members) {
                if (m == member) {
                    return nullptr;
                }
            }
        }
    }
    return domain;
}

void QoreSandboxBudgetStack::refuseIsolation(int tid, const void* owner, const std::string& domain,
        const std::string* caller_domain) {
    assert(!refused_owner);
    refused_owner = owner;
    qore_sandbox_refused_threads.fetch_add(1, std::memory_order_relaxed);
    try {
        // a mixed value is named as such (see qore_isolation_domain_is_mixed())
        refused_domain = qore_isolation_domain_is_mixed(domain) ? std::string("(more than one)") : domain;
        refused_caller_domain = !caller_domain ? std::string() : (qore_isolation_domain_is_mixed(*caller_domain)
            ? std::string("(more than one)") : *caller_domain);
    } catch (std::bad_alloc&) {
        // the exception is raised without the names
        refused_domain.clear();
        refused_caller_domain.clear();
    }
    // no code runs in the refused entry: the stack is closed, so the stack check at the entry of every function,
    // method and closure (in each execution mode) fails, and so does the next cancellation point
    refused_stack_closed = qore_sandbox_tighten_stack(1, refused_saved_stack_limit) != 0;
    thread_list.requestSandboxLimit(tid);
}

void QoreSandboxBudgetStack::raiseIsolation(ExceptionSink* xsink, const char* operation) const {
    assert(refused_owner);
    if (refused_domain.empty()) {
        xsink->raiseException("SANDBOX-ISOLATION-ERROR", "%s: code of another isolation domain cannot run in a "
            "trusted build that sandboxed code of a different isolation domain called", operation);
        return;
    }
    xsink->raiseException("SANDBOX-ISOLATION-ERROR", "%s: code of isolation domain '%s' cannot run in a trusted "
        "build that sandboxed code of isolation domain '%s' called", operation, refused_domain.c_str(),
        refused_caller_domain.c_str());
}

//! Returns true if \a sm (a plain manager or a composite) or one of its members has an isolation domain
static bool qore_sandbox_has_isolation_domain(const QoreSandboxManager* sm) {
    if (!sm) {
        return false;
    }
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        for (const QoreSandboxManager* member : *members) {
            if (QoreSandboxComposition::governingIsolationDomain(member)) {
                return true;
            }
        }
        return false;
    }
    return QoreSandboxComposition::governingIsolationDomain(sm) != nullptr;
}

void QoreSandboxBudgetStack::setIsolation(QoreSandboxManager* callers, QoreSandboxManager* own,
        QoreSandboxManager* creator) {
    assert(!charge_floors.empty());
    // the isolation of the outer build holds in a nested one, whoever enters it: an entry must pass every level
    QoreSandboxIsolation* outer = charge_floors.size() > 1 ? charge_floors[charge_floors.size() - 2].iso : nullptr;
    // only a caller of an isolation domain isolates anything: a host that sets no domains runs builds as without
    // isolation (no isolation is captured by their continuations)
    if (!outer && !qore_sandbox_has_isolation_domain(callers)) {
        return;
    }
    QoreSandboxIsolation* iso = new QoreSandboxIsolation(callers, outer);
    try {
        if (own) {
            iso->addCreator(own);
        }
        if (creator) {
            iso->addCreator(creator);
        }
    } catch (...) {
        iso->deref();
        throw;
    }
    charge_floors.back().iso = iso;
}

const std::string* QoreSandboxBudgetStack::isolationRefuses(const QoreSandboxManager* sm) const {
    const QoreSandboxIsolation* iso = charge_floors.empty() ? nullptr : charge_floors.back().iso;
    if (!iso) {
        return nullptr;
    }
    // every level is checked, also for the build's own code: the level of a build allows the sandboxes of the Program
    // that created it, and the outer and joined levels hold as well
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        for (const QoreSandboxManager* member : *members) {
            if (const std::string* domain = iso->refuses(member)) {
                return domain;
            }
        }
        return nullptr;
    }
    return iso->refuses(sm);
}

bool QoreSandboxBudgetStack::checkIsolation(int tid, QoreSandboxManager* sm, const void* owner) {
    if (const std::string* domain = isolationRefuses(sm)) {
        refuseIsolation(tid, owner, *domain, charge_floors.back().iso->callerDomain());
        return true;
    }
    return false;
}

bool QoreSandboxBudgetStack::hasMemoryChargeFor(const QoreSandboxManager* sm) const {
    if (!sm) {
        return false;
    }
    QoreSandboxCharge* cur = qore_sb_mem.charge;
    if (!cur) {
        return false;
    }
    const QoreSandboxMemoryAccount* acct = sm->getMemoryAccount();
    for (const QoreSandboxMemoryAccount* a : cur->accounts) {
        if (a == acct) {
            return true;
        }
    }
    return false;
}

void QoreSandboxBudgetStack::enter(int tid, QoreSandboxManager* sm, const void* owner) {
    assert(sm);
    // inside a call whose entry was refused, nothing more is recorded until it is left
    if (refused_owner) {
        return;
    }
    if (!charge_floors.empty()) {
        // inside a call whose limit cannot be enforced, nothing more is recorded until it is left, but the isolation
        // of the build still holds (qore#6536)
        if (lost_owner) {
            checkIsolation(tid, sm, owner);
            return;
        }
        enterInBuild(tid, sm, owner);
        return;
    }
    if (lost_owner) {
        return;
    }
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        for (QoreSandboxManager* member : *members) {
            // the constituents are plain managers, so their getters report their own limits
            enterSandbox(tid, member, owner);
            if (lost_owner) {
                return;
            }
        }
        return;
    }
    enterSandbox(tid, sm, owner);
}

void QoreSandboxBudgetStack::suspendCharge(const QoreSandboxManager* callers) {
    charge_floors.push_back({frames.size(), qore_sb_mem.charge, callers, nullptr});
    qore_sb_set_charge(nullptr);
}

void QoreSandboxBudgetStack::resumeCharge() {
    assert(!charge_floors.empty());
    QoreSandboxCharge* saved = charge_floors.back().saved;
    if (QoreSandboxIsolation* iso = charge_floors.back().iso) {
        iso->deref();
    }
    charge_floors.pop_back();
    qore_sb_set_charge(saved);
    flagOverLimit();
}

void QoreSandboxBudgetStack::flagOverLimit() {
    // the accounts of the thread are recorded before its limits are read (see QoreThreadList::setSandboxAccounts())
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (qore_sb_find_over_limit()) {
        qore_sb_flag_over_limit();
    }
}

//! Returns the tighter one of two stack limit addresses
static inline size_t qore_sandbox_tighter_stack(size_t a, size_t b) {
#ifdef STACK_DIRECTION_DOWN
    return a > b ? a : b;
#else
    return a < b ? a : b;
#endif
}

void QoreSandboxBudgetStack::suspendLoader() noexcept {
    // see reserveLoaderFloor(): nothing is allocated
    assert(charge_floors.capacity() > charge_floors.size());
    assert(!lost_owner && !refused_owner);
    // the isolation of a trusted build that the thread runs holds in the closure as well (qore#6536)
    QoreSandboxIsolation* iso = currentIsolation();
    if (iso) {
        iso->ref();
    }
    size_t stack_limit = 0;
    size_t outer;
    if (getOuterStackLimit(outer)) {
        stack_limit = qore_sandbox_swap_stack(outer);
    }
    charge_floors.push_back({frames.size(), qore_sb_mem.charge, nullptr, nullptr, iso, true, stack_limit});
    qore_sb_set_charge(nullptr);
}

void QoreSandboxBudgetStack::resumeLoader() {
    assert(!charge_floors.empty() && charge_floors.back().loader && charge_floors.back().frames == frames.size());
    size_t stack_limit = charge_floors.back().loader_stack_limit;
    resumeCharge();
    if (stack_limit) {
        qore_sandbox_restore_stack(stack_limit);
    }
}

//! Returns true if \a sm is one of the sandboxes of \a callers (a manager or a composite)
static bool qore_sandbox_is_caller(const QoreSandboxManager* callers, const QoreSandboxManager* sm) {
    if (!callers) {
        return false;
    }
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(callers)) {
        return std::find(members->begin(), members->end(), sm) != members->end();
    }
    return callers == sm;
}

bool QoreSandboxBudgetStack::isBuildOwnSandbox(size_t floor_frames, const QoreSandboxManager* sm) const {
    // the carriers of the build's own entries are on the stack above the floor, also in a continuation, which
    // captures them
    for (size_t i = floor_frames; i < frames.size(); ++i) {
        const QoreSandboxCallBudget* b = frames[i].budget;
        if (b->build_own_carrier && b->manager == sm) {
            return true;
        }
    }
    return false;
}

bool QoreSandboxBudgetStack::hasFrameBelow(size_t floor_frames, QoreSandboxManager* const* managers,
        size_t count) const {
    assert(floor_frames <= frames.size());
    for (size_t i = 0; i < floor_frames; ++i) {
        for (size_t n = 0; n < count; ++n) {
            if (frames[i].budget->manager == managers[n]) {
                return true;
            }
        }
    }
    return false;
}

void QoreSandboxBudgetStack::enterBuildOwn(int tid, QoreSandboxManager* sm, const void* owner) {
    assert(sm);
    if (refused_owner) {
        return;
    }
    assert(!charge_floors.empty());
    if (lost_owner) {
        checkIsolation(tid, sm, owner);
        return;
    }
    enterInBuild(tid, sm, owner, true);
}

void QoreSandboxBudgetStack::enterInBuild(int tid, QoreSandboxManager* sm, const void* owner, bool build_own) {
    assert(!charge_floors.empty());
    // the sandbox is never null (enter(), enterBuildOwn()): its members are read with the overload for a sandbox, as
    // the one for a pointer gives none for a null pointer, which made the loops below read the sandbox itself through
    // a null pointer on that path for GCC's checks once the getters are inlined (qore#7936)
    assert(sm);
    const BuildFloor& floor = charge_floors.back();
    const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(*sm);
    QoreSandboxManager* const* first = members ? members->data() : &sm;
    const size_t count = members ? members->size() : 1;
    // code that the caller's code runs (any sandbox, also in a thread that the caller's code started in the build) is
    // a part of the caller's call, as a nested call is: it is charged to the charge of the innermost carrier as well,
    // if that carries the caller's code; a carrier of the build's own code or of code that the build runs by itself is
    // not chained
    const QoreSandboxCallBudget* outer_caller = nullptr;
    if (!build_own) {
        for (size_t i = frames.size(); i > floor.frames; --i) {
            const QoreSandboxCallBudget* b = frames[i - 1].budget;
            if (b->carrier) {
                if (b->caller_carrier) {
                    outer_caller = b;
                }
                break;
            }
        }
    }
    // an entry of sandboxes that the build entered as its own only is the build's own code (the Program that created
    // the capability, entered again for the callback), unless the caller's code runs it: the creator's code that the
    // caller's code calls is a part of the caller's call (and is not charged to the creator: see below)
    if (!build_own && !outer_caller) {
        build_own = true;
        for (size_t n = 0; n < count; ++n) {
            if (!isBuildOwnSandbox(floor.frames, first[n])) {
                build_own = false;
                break;
            }
        }
    }

    // the code of another tenant never runs in a build that a tenant entered, nor in its continuations or nested
    // builds; the build's own code is allowed by the level of its build, and checked against the others (qore#6536)
    if (floor.iso && checkIsolation(tid, sm, owner)) {
        return;
    }

    // a charge that the same entry made current already (a Program is entered with its own sandbox and the sandbox
    // that it keeps, in two calls with the same owner) is kept in the union below; a charge that another entry made
    // current (the build's, the creator's) is not
    QoreSandboxCharge* same_entry = (!build_own && frames.size() > floor.frames && frames.back().owner == owner)
        ? qore_sb_mem.charge : nullptr;

    // the budgets of the sandboxes that have none (their charges are not made current in the build: see below)
    for (size_t n = 0; n < count; ++n) {
        if (!hasBudgetFor(first[n])) {
            startBudget(tid, first[n], QoreSandboxCallLimits(*first[n]), owner);
            if (lost_owner) {
                return;
            }
        }
    }

    // the code is the caller's code if a sandbox that governed the caller when the build started governs it: it is
    // charged to the caller's call as well, as when the caller calls it directly; code that no sandbox of the caller
    // governs (the build's own code, the code of other sandboxes that the build calls) is charged to its own
    // sandboxes only, never to the caller and never to the build's charge
    bool caller_code = false;
    for (size_t n = 0; n < count && !build_own; ++n) {
        if (qore_sandbox_is_caller(floor.callers, first[n])) {
            caller_code = true;
            break;
        }
    }
    // the barrier of a module's initialization hides the sandboxes of the code that loads it: its code is known by the
    // budgets of its calls (see suspendLoader())
    if (!build_own && !caller_code && floor.loader) {
        caller_code = hasFrameBelow(floor.frames, first, count);
    }

    // the code runs under the budgets of its sandboxes that are below the build (the caller's ongoing calls): they
    // are pushed again without being attached again, so that a continuation of the code (a thread that it starts)
    // captures them; then the union of the charges of all of its budgets (and of the caller's call for the caller's
    // code) is made current with a budget of its own, which a continuation captures last, so it is its charge too
    QoreSandboxCharge* charge = nullptr;
    QoreSandboxCallBudget* carrier = nullptr;
    try {
        std::vector<QoreSandboxMemoryAccount*> accounts;
        auto add = [&accounts] (const QoreSandboxCharge* c) {
            if (!c) {
                return;
            }
            for (QoreSandboxMemoryAccount* account : c->accounts) {
                if (std::find(accounts.begin(), accounts.end(), account) == accounts.end()) {
                    accounts.push_back(account);
                }
            }
        };
        // the account of a sandbox itself, not those of the charge of its budget, which may chain the charge of the
        // code that called it when its budget started (the caller of the build, for the Program that created it)
        auto accounts_add_own = [&accounts] (QoreSandboxManager* member) {
            QoreSandboxMemoryAccount* account = member->getMemoryAccount();
            if (std::find(accounts.begin(), accounts.end(), account) == accounts.end()) {
                accounts.push_back(account);
            }
        };
        if (caller_code) {
            add(floor.saved);
        }
        if (outer_caller) {
            add(outer_caller->charge);
        }
        add(same_entry);
        for (size_t n = 0; n < count; ++n) {
            QoreSandboxManager* member = first[n];
            // the newest budget of the sandbox, below the build or started in it
            QoreSandboxCallBudget* budget = nullptr;
            size_t index = 0;
            for (size_t i = frames.size(); i > 0; --i) {
                if (frames[i - 1].budget->manager == member) {
                    budget = frames[i - 1].budget;
                    index = i - 1;
                    break;
                }
            }
            if (!budget) {
                continue;
            }
            // the sandboxes of the Program that created the capability govern the code that the build's code calls (a
            // stricter caller governs the code that it calls), so they are members of the composite sandbox of that
            // code; their accounts are charged by the build's own entries only (see enterBuildOwn())
            if (member->getMemoryLimit() > 0 && (build_own || !isBuildOwnSandbox(floor.frames, member))) {
                accounts_add_own(member);
            }
            if (index < floor.frames) {
                frames.push_back({budget, owner, true, 0, 0, 0, nullptr, false, false, q_object_destructor_depth()});
                budget->ref();
            }
        }
        charge = new QoreSandboxCharge(std::move(accounts));
        for (QoreSandboxMemoryAccount* account : charge->accounts) {
            account->ref();
        }
        carrier = new QoreSandboxCallBudget(sm, QoreSandboxCallLimits(), charge);
        carrier->carrier = true;
        carrier->caller_carrier = caller_code || outer_caller;
        carrier->build_own_carrier = build_own;
        charge = nullptr;
        frames.push_back({carrier, owner, false, 0, 0, 0, nullptr, false, false, q_object_destructor_depth()});
    } catch (std::bad_alloc&) {
        if (charge) {
            charge->unhold();
        }
        if (carrier) {
            carrier->deref();
        }
        // the code is refused at its next cancellation point rather than run uncharged
        lose(tid, owner, QSB_LIMIT_MEMORY, QoreSandboxCallLimits());
        return;
    }
    Frame& frame = frames.back();
    frame.saved_charge = qore_sb_set_charge(carrier->charge);
    frame.charge_set = true;
    // the loader's code has the stack limit of the loader's calls again, which the module's init closure does not have.
    // The floor of a build or of another module's init closure that the closure runs records no such limit, as the
    // thread does not have it there: the limit of every init closure that the code is below is applied
    for (size_t i = build_own ? 0 : charge_floors.size(); i; --i) {
        const BuildFloor& f = charge_floors[i - 1];
        if (!f.loader || !f.loader_stack_limit || !hasFrameBelow(f.frames, first, count)) {
            continue;
        }
        size_t saved;
        if (size_t applied = qore_sandbox_tighten_stack_to(f.loader_stack_limit, saved)) {
            if (!frame.applied_stack_limit) {
                frame.saved_stack_limit = saved;
            }
            frame.applied_stack_limit = applied;
        }
    }
}

void QoreSandboxBudgetStack::pushFrame(QoreSandboxCallBudget* budget, const void* owner) {
    frames.push_back({budget, owner, false, 0, 0, 0, nullptr, false, false, q_object_destructor_depth()});
    Frame& frame = frames.back();
    if (budget->limits.stack_bytes > 0) {
        frame.applied_stack_limit = qore_sandbox_tighten_stack(budget->limits.stack_bytes, frame.saved_stack_limit,
            &frame.own_stack_limit);
    }
    // the memory of the storage the thread creates from now on is charged to the call
    if (budget->charge) {
        frame.saved_charge = qore_sb_set_charge(budget->charge);
        frame.charge_set = true;
    }
}

QoreSandboxCallBudget* QoreSandboxBudgetStack::popFrame() {
    assert(!frames.empty());
    Frame& frame = frames.back();
    if (frame.charge_set) {
        qore_sb_set_charge(frame.saved_charge);
    }
    qore_sandbox_leave_stack(frame.applied_stack_limit, frame.saved_stack_limit, frames.size());
    QoreSandboxCallBudget* budget = frame.budget;
    frames.pop_back();
    return budget;
}

//! Creates the charge of a call into a sandbox with a memory limit: its account and the accounts of the enclosing call
//! with a memory limit, if any; may throw std::bad_alloc
static QoreSandboxCharge* qore_sandbox_new_charge(QoreSandboxManager* sm) {
    QoreSandboxCharge* outer = qore_sb_mem.charge;
    std::vector<QoreSandboxMemoryAccount*> accounts;
    accounts.reserve(1 + (outer ? outer->accounts.size() : 0));
    accounts.push_back(sm->getMemoryAccount());
    if (outer) {
        accounts.insert(accounts.end(), outer->accounts.begin(), outer->accounts.end());
    }
    // the references are taken once nothing can fail any more
    QoreSandboxCharge* charge = new QoreSandboxCharge(std::move(accounts));
    for (QoreSandboxMemoryAccount* account : charge->accounts) {
        account->ref();
    }
    return charge;
}

//! the number of the last entry into a sandbox with a limit (see QoreSandboxCallBudget::entry_id)
static std::atomic<uint64_t> qore_sandbox_entry_count{0};

void QoreSandboxBudgetStack::enterSandbox(int tid, QoreSandboxManager* sm, const void* owner) {
    if (!hasBudgetFor(sm)) {
        startBudget(tid, sm, QoreSandboxCallLimits(*sm), owner);
        return;
    }
    // A shared cleanup budget (charge == nullptr) can be on the stack; install a fresh per-entry memory charge so the
    // sandbox's memory limit and any enclosing call's accounts are enforced (qore#9788).
    if (int64 memory = sm->getMemoryLimit(); memory > 0 && !hasMemoryChargeFor(sm)) {
        startMemoryBudget(tid, sm, memory, owner);
    }
}

void QoreSandboxBudgetStack::startMemoryBudget(int tid, QoreSandboxManager* sm, int64 memory_bytes,
        const void* owner) {
    QoreSandboxCallLimits limits;
    limits.memory_bytes = memory_bytes;
    startBudget(tid, sm, limits, owner);
}

void QoreSandboxBudgetStack::startBudget(int tid, QoreSandboxManager* sm, const QoreSandboxCallLimits& limits,
        const void* owner) {
    const unsigned kinds = limits.kinds();
    if (!kinds) {
        return;
    }
#ifdef DEBUG
    if (qore_sandbox_dbg_fail_budget()) {
        lose(tid, owner, kinds, limits);
        return;
    }
#endif
    QoreSandboxCallBudget* budget;
    try {
        QoreSandboxCharge* charge = limits.memory_bytes > 0 ? qore_sandbox_new_charge(sm) : nullptr;
        try {
            budget = new QoreSandboxCallBudget(sm, limits, charge);
        } catch (...) {
            if (charge) {
                charge->unhold();
            }
            throw;
        }
    } catch (std::bad_alloc&) {
        lose(tid, owner, kinds, limits);
        return;
    }
    // the budgets that one entry starts (for a Program's own sandbox, for that of the code that created it, for each
    // member of a composition) have one number
    budget->entry_id = !frames.empty() && frames.back().owner == owner && !frames.back().attached
            && !frames.back().shared && frames.back().budget->entry_id
        ? frames.back().budget->entry_id : qore_sandbox_entry_count.fetch_add(1, std::memory_order_relaxed) + 1;
    try {
        pushFrame(budget, owner);
    } catch (std::bad_alloc&) {
        budget->deref();
        lose(tid, owner, kinds, limits);
        return;
    }
    if (budget->isTimed() && QoreSandboxBudgetTimer::attach(budget, tid, true) != QoreSandboxBudgetTimer::ATTACHED) {
        popFrame()->deref();
        lose(tid, owner, kinds, limits);
    }
}

void QoreSandboxBudgetStack::attach(int tid, const QoreSandboxBudgetList& budgets, const void* owner,
        bool in_build, QoreSandboxIsolation* iso, bool continued) {
    if (refused_owner) {
        return;
    }
    // a continuation that runs on the thread of a build keeps that build's isolation as well (qore#6536)
    QoreSandboxIsolation* current = charge_floors.empty() ? nullptr : charge_floors.back().iso;
    // the floor of a continuation in a build is pushed also for a continuation of a call whose limits cannot be
    // enforced: the isolation of the build holds in it (qore#6536)
    if ((in_build || current) && (!lost_owner || iso || current)) {
        // the code that a continuation of code in a trusted build runs is charged to the sandboxes that govern it,
        // as in the build (see enterInBuild()); it has no caller: no sandbox code is the caller's there; the
        // isolation of the build holds in it (qore#6536)
        QoreSandboxIsolation* floor_iso = nullptr;
        try {
            if (iso && current && iso != current) {
                floor_iso = QoreSandboxIsolation::join(iso, current);
            } else {
                floor_iso = iso ? iso : current;
                if (floor_iso) {
                    floor_iso->ref();
                }
            }
            charge_floors.push_back({frames.size(), nullptr, nullptr, owner, floor_iso});
        } catch (std::bad_alloc&) {
            if (floor_iso) {
                floor_iso->deref();
            }
            // an isolation that cannot be recorded: no code runs in the continuation (the stack is closed); inside a
            // call whose limits cannot be enforced, which is already lost, it is refused instead
            if (lost_owner || iso || current) {
                // an isolation that cannot be recorded refuses the continuation's code (the names are not copied)
                refuseIsolation(tid, owner, std::string(), nullptr);
            } else {
                lose(tid, owner, QSB_LIMIT_MEMORY, QoreSandboxCallLimits());
            }
            return;
        }
    }
    if (lost_owner) {
        return;
    }
    for (QoreSandboxCallBudget* budget : budgets) {
        if (budget->lost_kinds) {
            // a continuation of a call whose limits cannot be enforced; their values are not known here
            lose(tid, owner, budget->lost_kinds, QoreSandboxCallLimits());
            return;
        }
#ifdef DEBUG
        if (qore_sandbox_dbg_fail_budget()) {
            lose(tid, owner, budget);
            return;
        }
#endif
        try {
            pushFrame(budget, owner);
        } catch (std::bad_alloc&) {
            lose(tid, owner, budget);
            return;
        }
        frames.back().attached = true;
        frames.back().continued = continued;
        budget->ref();
        if (budget->isTimed()
                && QoreSandboxBudgetTimer::attach(budget, tid, false) != QoreSandboxBudgetTimer::ATTACHED) {
            popFrame()->deref();
            lose(tid, owner, budget);
            return;
        }
        // checked after the thread was attached under the watchdog lock: either the watchdog copied the TID and sets
        // the bit, or it had already set the flag, which is seen here
        if (budget->isExpired()) {
            thread_list.requestSandboxLimit(tid);
        }
    }
    // the same for a memory limit that the continued call has exceeded; only the thread itself flags it, without a
    // lock.  The destructors that a deletion or an object's release runs under these budgets are not checked, as a new
    // call is not (see flagOverLimit())
    if (continued) {
        flagOverLimit();
    }
}

void QoreSandboxBudgetStack::lose(int tid, const void* owner, const QoreSandboxCallBudget* budget) {
    lose(tid, owner, budget->getKinds(), budget->limits);
}

void QoreSandboxBudgetStack::lose(int tid, const void* owner, unsigned kinds, const QoreSandboxCallLimits& limits) {
    assert(!lost_owner);
    assert(kinds);
    lost_owner = owner;
    lost_kinds = kinds;
    lost_limits = limits;
    // a call with a stack limit that is not enforced must not recurse: the next stack check fails
    if (kinds & QSB_LIMIT_STACK) {
        lost_stack_closed = qore_sandbox_tighten_stack(1, lost_saved_stack_limit) != 0;
    }
    // the next cancellation point fails
    thread_list.requestSandboxLimit(tid);
}

void QoreSandboxBudgetStack::leaveIntern(int tid, const void* owner) {
    bool limited = false;
    if (refused_owner == owner) {
        if (refused_stack_closed) {
            qore_sandbox_restore_stack(refused_saved_stack_limit);
            refused_stack_closed = false;
        }
        refused_owner = nullptr;
        qore_sandbox_refused_threads.fetch_sub(1, std::memory_order_relaxed);
        limited = true;
    }
    if (lost_owner == owner) {
        // the lost call is left first: it was the last one entered
        if (lost_stack_closed) {
            qore_sandbox_restore_stack(lost_saved_stack_limit);
            lost_stack_closed = false;
        }
        lost_owner = nullptr;
        lost_kinds = 0;
        lost_limits = QoreSandboxCallLimits();
        limited = true;
    }
    bool left_cleanup = false;
    const size_t old_frames = frames.size();
    while (!frames.empty() && frames.back().owner == owner) {
        const bool shared = frames.back().shared;
        // the thread does not look for the limit any more, but the other threads of the call do
        if (frames.back().charge_set) {
            qore_sb_pass_on_over_limit();
        }
        QoreSandboxCallBudget* budget = popFrame();
        if (budget->isCleanup()) {
            left_cleanup = true;
        }
        if (!shared && budget->isTimed()) {
            QoreSandboxBudgetTimer::detach(budget, tid);
        }
        if (budget->isExpired()) {
            limited = true;
        }
        // other threads and later runs of a continuation can share the budget
        resetMemoryRest(budget);
        budget->deref();
    }
    // if a cleanup budget that superseded an expired outer budget was just popped, re-assert the limit bit
    // so the outer call's expired budget is observed immediately on return (qore#9788)
    if (left_cleanup && !lost_owner && !refused_owner && findExpired()) {
        thread_list.requestSandboxLimit(tid);
    }
    // the floor of a continuation in a trusted build (see attach())
    if (!charge_floors.empty() && charge_floors.back().owner == owner) {
        assert(charge_floors.back().frames == frames.size());
        if (QoreSandboxIsolation* iso = charge_floors.back().iso) {
            iso->deref();
        }
        charge_floors.pop_back();
    }
    if (frames.size() != old_frames) {
        // the frames can have been those of a continuation, which has cleared the bit for its own charge
        flagOverLimit();
    }
    // the limit bit is cleared when the thread has left every expired call and is not over a memory limit any more;
    // it is checked again under the thread list lock, so a budget expiring meanwhile keeps it set
    if ((limited || (thread_list.getCancelBits(tid) & QCR_SANDBOX_LIMIT)) && !lost_owner && !refused_owner) {
        clearLimit(tid);
    }
}

void QoreSandboxBudgetStack::clearLimit(int tid) const {
    if (thread_list.clearSandboxLimit(tid, *this)) {
        resetMemoryRests();
        // a limit that the budget for the cleanup after it stands in for is pending again after the cleanup
        bool superseded = false;
        // one that expired meanwhile sets the bit again, and is pending as well
        if (!findExpired(&superseded) && !superseded) {
            qore_note_no_limit_pending();
        }
    }
    if (frames.empty()) {
        qore_reset_walk_past_limit();
    }
}

void QoreSandboxBudgetStack::capture(QoreSandboxBudgetList& out) const {
    if (lost_owner) {
        // the static budget is referenced like any other, so that dereferencing the list never frees it
        QoreSandboxCallBudget* lost = qore_sandbox_lost_budget(lost_kinds);
        out.push_back(lost);
        lost->ref();
        return;
    }
    // inside a trusted build, only the budgets entered in it (the frames of the caller's code that it calls included)
    size_t start = charge_floors.empty() ? 0 : charge_floors.back().frames;
    out.reserve(out.size() + frames.size() - start);
    for (size_t i = start; i < frames.size(); ++i) {
        frames[i].budget->ref();
        out.push_back(frames[i].budget);
    }
}

void QoreSandboxBudgetStack::captureOwner(const void* owner, QoreSandboxBudgetList& out) const {
    if (lost_owner == owner) {
        // referenced like any other budget (see capture())
        QoreSandboxCallBudget* lost = qore_sandbox_lost_budget(lost_kinds);
        out.push_back(lost);
        lost->ref();
        return;
    }
    for (const Frame& frame : frames) {
        if (frame.owner == owner) {
            out.push_back(frame.budget);
            frame.budget->ref();
        }
    }
}

void QoreSandboxBudgetStack::captureOwnerUnique(const void* owner, QoreSandboxBudgetList& out) const {
    auto add_unique = [&out](QoreSandboxCallBudget* b) {
        for (const QoreSandboxCallBudget* existing : out) {
            if (existing == b || (!b->lost_kinds && !existing->lost_kinds
                    && existing->manager == b->manager)) {
                return;
            }
        }
        out.push_back(b);
        b->ref();
    };
    if (lost_owner == owner) {
        // do not record a lost-budget marker into a shared release scope: selectFor() applies lost markers to every
        // sandbox in the scope, which would cause unrelated sandboxes in the same release to raise SANDBOX-ERROR
        return;
    }
    for (const Frame& frame : frames) {
        if (frame.owner == owner && !frame.budget->lost_kinds) {
            add_unique(frame.budget);
        }
    }
}

// documented in the header
bool qore_sandbox_budget_of(const QoreSandboxManager* manager, const QoreSandboxManager* sm) {
    if (!sm) {
        return false;
    }
    if (manager == sm) {
        return true;
    }
    if (const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(sm)) {
        for (const QoreSandboxManager* member : *members) {
            if (manager == member) {
                return true;
            }
        }
    }
    return false;
}

void QoreSandboxBudgetStack::selectFor(const QoreSandboxBudgetList& in, const QoreSandboxManager* own,
        const QoreSandboxManager* creator, QoreSandboxBudgetList& out) const {
    for (QoreSandboxCallBudget* budget : in) {
        // the budget that marks a call whose limits cannot be enforced applies to each entry of the call
        if (!budget->lost_kinds && !qore_sandbox_budget_of(budget->manager, own)
            && !qore_sandbox_budget_of(budget->manager, creator)) {
            continue;
        }
        // a budget that the thread has already applies (the entry is made within a call under it), and one budget of
        // each sandbox is taken: the innermost deletion's, which comes first
        bool have = false;
        for (const Frame& frame : frames) {
            if (frame.budget == budget) {
                have = true;
                break;
            }
        }
        for (size_t i = 0; !have && i < out.size(); ++i) {
            have = out[i] == budget || (!budget->lost_kinds && out[i]->manager == budget->manager);
        }
        if (have) {
            continue;
        }
        out.push_back(budget);
        budget->ref();
    }
}

QoreSandboxCallBudget* QoreSandboxBudgetStack::findOverFor(const QoreSandboxBudgetList& in,
        const QoreSandboxManager* own, const QoreSandboxManager* creator) {
    for (QoreSandboxCallBudget* budget : in) {
        // the budget of a call whose limits cannot be enforced never expires: each entry raises SANDBOX-ERROR
        if (!budget->lost_kinds && budget->isOver() && (qore_sandbox_budget_of(budget->manager, own)
                || qore_sandbox_budget_of(budget->manager, creator))) {
            return budget;
        }
    }
    return nullptr;
}

bool QoreSandboxBudgetStack::hasActiveFor(const QoreSandboxManager* own,
        const QoreSandboxManager* creator) const {
    for (const Frame& frame : frames) {
        if (!frame.budget->lost_kinds && (qore_sandbox_budget_of(frame.budget->manager, own)
                || qore_sandbox_budget_of(frame.budget->manager, creator))) {
            return true;
        }
    }
    return false;
}

bool QoreSandboxBudgetStack::hasBudgetOnFrames(const QoreSandboxCallBudget* budget) const {
    for (const Frame& frame : frames) {
        if (frame.budget == budget) {
            return true;
        }
    }
    return false;
}

bool QoreSandboxBudgetStack::isExpiredFor(const QoreSandboxCallBudget* b, const QoreSandboxManager* own,
        const QoreSandboxManager* creator) {
    return !b->lost_kinds && !b->isCleanup() && b->isOver()
        && (qore_sandbox_budget_of(b->manager, own) || qore_sandbox_budget_of(b->manager, creator));
}

QoreSandboxCallBudget* QoreSandboxBudgetStack::findExpiredFor(const QoreSandboxManager* own,
        const QoreSandboxManager* creator, const QoreProgramDeletionBudgetScope* del_scope) const {
    for (auto i = frames.rbegin(), e = frames.rend(); i != e; ++i) {
        if (isExpiredFor(i->budget, own, creator)) {
            return i->budget;
        }
    }
    for (const QoreProgramDeletionBudgetScope* s = del_scope; s; s = s->getPrev()) {
        for (QoreSandboxCallBudget* b : s->getBudgets()) {
            if (isExpiredFor(b, own, creator)) {
                return b;
            }
        }
    }
    return nullptr;
}

QoreSandboxCallBudget* QoreSandboxBudgetStack::findCleanupOverFor(const QoreSandboxManager* sm) const {
    for (const Frame& frame : frames) {
        if (frame.budget->isCleanup() && frame.budget->isOver() && qore_sandbox_budget_of(frame.budget->manager, sm)) {
            return frame.budget;
        }
    }
    return nullptr;
}

bool QoreSandboxBudgetStack::hasEndingCleanupFor(const QoreSandboxManager* own,
        const QoreSandboxManager* creator) const {
    for (const Frame& frame : frames) {
        const QoreSandboxCallBudget* b = frame.budget;
        if (isEndingCleanup(b) && (qore_sandbox_budget_of(b->manager, own)
                || qore_sandbox_budget_of(b->manager, creator))) {
            return true;
        }
    }
    return false;
}

bool QoreSandboxBudgetStack::isEndingCleanup(const QoreSandboxCallBudget* b) {
    return b->isCleanup() && !b->lost_kinds && !b->isOver()
        && (b->limits.wall_time_ms > 0 || b->limits.cpu_time_ms > 0);
}

bool QoreSandboxBudgetStack::cleanupEnds(const QoreSandboxCallBudget* b1) const {
    const QoreSandboxCallBudget* b2 = b1->getCleanupBudget();
    return b2 && (b2->isOver() || (isEndingCleanup(b2) && hasBudgetOnFrames(b2)));
}

bool QoreSandboxBudgetStack::hasEndingCleanupForAll(const QoreSandboxManager* own,
        const QoreSandboxManager* creator, const QoreProgramDeletionBudgetScope* del_scope) const {
    // a thread that the cleanup started has this budget, but not the one that ended before
    if (!hasEndingCleanupFor(own, creator)) {
        return false;
    }
    // each budget that has expired, also those of the members of a combined sandbox: each member has its own
    for (const Frame& frame : frames) {
        if (isExpiredFor(frame.budget, own, creator) && !cleanupEnds(frame.budget)) {
            return false;
        }
    }
    for (const QoreProgramDeletionBudgetScope* s = del_scope; s; s = s->getPrev()) {
        for (const QoreSandboxCallBudget* b : s->getBudgets()) {
            if (isExpiredFor(b, own, creator) && !cleanupEnds(b)) {
                return false;
            }
        }
    }
    return true;
}

QoreSandboxBudgetStack::CleanupAttach QoreSandboxBudgetStack::attachCleanup(int tid, QoreSandboxCallBudget* b1,
        const void* owner, bool refuse_on_cleanup_over, QoreSandboxCallBudget*& over) {
    bool newly_created = false;
    QoreSandboxCallBudget* b2 = b1->getOrCreateCleanupBudget(&newly_created);
    if (!b2) {
        if (refuse_on_cleanup_over && b1->isCleanupAllocFailed()) {
            over = b1;
            return CleanupAttach::Refused;
        }
        return CleanupAttach::Done;
    }
    if (refuse_on_cleanup_over && b2->isOver()) {
        over = b2;
        return CleanupAttach::Refused;
    }
    // for the destructor of an existing object also one that is over, so that any loop or wait stops immediately
    if (!hasBudgetOnFrames(b2)) {
        try {
            pushFrame(b2, owner);
        } catch (std::bad_alloc&) {
            if (newly_created) {
                b2->setUsedUp(b1->expired_kind);
            }
            lose(tid, owner, b2);
            return CleanupAttach::Lost;
        }
        frames.back().attached = true;
        b2->ref();
        if (b2->isTimed()
                && QoreSandboxBudgetTimer::attach(b2, tid, newly_created) != QoreSandboxBudgetTimer::ATTACHED) {
            popFrame()->deref();
            if (newly_created) {
                b2->setUsedUp(b1->expired_kind);
            }
            lose(tid, owner, b2);
            return CleanupAttach::Lost;
        }
        if (b2->isExpired()) {
            thread_list.requestSandboxLimit(tid);
        } else if (!b2->isOver() && !lost_owner && !refused_owner && !findExpired()) {
            // clear QCR_SANDBOX_LIMIT while b2 supersedes expired b1 so cleanup runs without false hits
            thread_list.clearSandboxLimit(tid, *this);
        }
    }
    // b2 carries charge == nullptr so it can be shared across calls without freezing an earlier call's
    // outer memory accounts; install a fresh per-entry memory charge on b2's own manager when the sandbox
    // has a memory limit (qore#9788).
    QoreSandboxManager* b2_sm = b2->manager;
    if (b2->limits.memory_bytes > 0 && b2_sm && charge_floors.empty() && !lost_owner
            && !hasMemoryChargeFor(b2_sm)) {
        size_t before = frames.size();
        startMemoryBudget(tid, b2_sm, b2->limits.memory_bytes, owner);
        if (lost_owner) {
            return CleanupAttach::Lost;
        }
        if (frames.size() > before) {
            frames.back().budget->cleanup_for_id = b2->getId();
        }
    }
    return CleanupAttach::Done;
}

bool QoreSandboxBudgetStack::attachCleanupOrCheckRefuse(int tid, const QoreSandboxManager* own,
        const QoreSandboxManager* creator, const void* owner, const QoreProgramDeletionBudgetScope* del_scope,
        ExceptionSink* xsink, bool refuse_on_cleanup_over, const char* operation) {
    if ((!own && !creator) || refused_owner || lost_owner) {
        return false;
    }
    const QoreSandboxManager* mgrs[2] = {own, creator};
    for (const QoreSandboxManager* sm : mgrs) {
        if (!sm || !sm->getUncontrolledApiPolicy()) {
            continue;
        }
        QoreSandboxCallBudget* over = nullptr;
        if (!refuse_on_cleanup_over) {
            // the destructor of an existing object: a host part in the deletion of a Program and the deletion itself
            // can each have a budget of the sandbox that has expired, and so can the members of a combined sandbox;
            // the destructor has the second budget of each of them, not only of the innermost one (see
            // hasEndingCleanupForAll()); frames are added only above those that are looked at
            for (size_t i = frames.size(); i; --i) {
                QoreSandboxCallBudget* b = frames[i - 1].budget;
                if (isExpiredFor(b, sm, nullptr) && attachCleanup(tid, b, owner, false, over) == CleanupAttach::Lost) {
                    return false;
                }
            }
            for (const QoreProgramDeletionBudgetScope* s = del_scope; s; s = s->getPrev()) {
                for (QoreSandboxCallBudget* b : s->getBudgets()) {
                    if (isExpiredFor(b, sm, nullptr)
                            && attachCleanup(tid, b, owner, false, over) == CleanupAttach::Lost) {
                        return false;
                    }
                }
            }
            continue;
        }
        if (QoreSandboxCallBudget* b1 = findExpiredFor(sm, nullptr, del_scope)) {
            if (attachCleanup(tid, b1, owner, true, over) == CleanupAttach::Lost) {
                return false;
            }
        } else {
            // a thread that the cleanup started has only the budget for the cleanup
            over = findCleanupOverFor(sm);
        }
        if (over) {
            if (xsink) {
                raise(over, xsink, operation);
            }
            return true;
        }
    }
    return false;
}

bool QoreSandboxBudgetStack::checkPostExpiryFor(const QoreSandboxManager* own, const QoreSandboxManager* creator,
        const QoreProgramDeletionBudgetScope* del_scope, ExceptionSink* xsink, const char* operation) const {
    if (!own && !creator) {
        return false;
    }
    const QoreSandboxManager* mgrs[2] = {own, creator};
    for (const QoreSandboxManager* sm : mgrs) {
        if (!sm) {
            continue;
        }
        QoreSandboxCallBudget* b1 = findExpiredFor(sm, nullptr, del_scope);
        if (!b1) {
            // a thread that the cleanup started has only the budget for the cleanup
            if (QoreSandboxCallBudget* b2 = findCleanupOverFor(sm)) {
                if (xsink) {
                    raise(b2, xsink, operation);
                }
                return true;
            }
            continue;
        }
        if (sm->getUncontrolledApiPolicy()) {
            QoreSandboxCallBudget* b2 = b1->getCleanupBudget();
            if (b2 && b2->isOver()) {
                if (xsink) {
                    raise(b2, xsink, operation);
                }
                return true;
            }
            if (b1->isCleanupAllocFailed()) {
                if (xsink) {
                    raise(b1, xsink, operation);
                }
                return true;
            }
        } else {
            if (xsink) {
                raise(b1, xsink, operation);
            }
            return true;
        }
    }
    return false;
}

bool QoreSandboxBudgetStack::checkPostExpiryAny(const QoreProgramDeletionBudgetScope* del_scope,
        ExceptionSink* xsink, const char* operation) const {
    auto check_budget = [this, xsink, operation](QoreSandboxCallBudget* b1) -> bool {
        if (!b1 || b1->lost_kinds || !b1->isOver()) {
            return false;
        }
        // a budget for the cleanup that is over allows nothing, also in a thread that has only this one
        if (!b1->isCleanup() && b1->manager && b1->manager->getUncontrolledApiPolicy()) {
            QoreSandboxCallBudget* b2 = b1->getCleanupBudget();
            if (b2 && b2->isOver()) {
                if (xsink) {
                    raise(b2, xsink, operation);
                }
                return true;
            }
            if (b1->isCleanupAllocFailed()) {
                if (xsink) {
                    raise(b1, xsink, operation);
                }
                return true;
            }
            return false;
        }
        if (xsink) {
            raise(b1, xsink, operation);
        }
        return true;
    };
    for (const Frame& frame : frames) {
        if (check_budget(frame.budget)) {
            return true;
        }
    }
    for (const QoreProgramDeletionBudgetScope* d = del_scope; d; d = d->getPrev()) {
        for (QoreSandboxCallBudget* b : d->getBudgets()) {
            if (check_budget(b)) {
                return true;
            }
        }
    }
    return false;
}

QoreSandboxCallBudget* QoreSandboxBudgetStack::findFrameExpiredFor(const QoreSandboxManager* own,
        const QoreSandboxManager* creator) const {
    for (const Frame& frame : frames) {
        QoreSandboxCallBudget* budget = frame.budget;
        if (!budget->lost_kinds && budget->isExpired() && (qore_sandbox_budget_of(budget->manager, own)
                || qore_sandbox_budget_of(budget->manager, creator))) {
            return budget;
        }
    }
    return nullptr;
}

bool QoreSandboxBudgetStack::otherExpired(const QoreSandboxCallBudget* budget) const {
    for (const Frame& frame : frames) {
        if (frame.budget != budget && frame.budget->manager == budget->manager && !frame.budget->lost_kinds
                && frame.budget->isExpired()) {
            return true;
        }
    }
    return false;
}

void QoreSandboxBudgetStack::noteExpiredBefore(const void* owner) {
    for (auto i = frames.rbegin(), e = frames.rend(); i != e && i->owner == owner; ++i) {
        i->expired_before = !i->budget->lost_kinds && otherExpired(i->budget);
    }
}

void QoreSandboxBudgetStack::markUsedUp(const void* owner, const QoreSandboxBudgetList& in) const {
    for (auto i = frames.rbegin(), e = frames.rend(); i != e && i->owner == owner; ++i) {
        if (!i->budget->lost_kinds && !i->expired_before
                && std::find(in.begin(), in.end(), i->budget) != in.end()) {
            QoreSandboxCallBudget* other = nullptr;
            for (const Frame& frame : frames) {
                if (frame.budget != i->budget && frame.budget->manager == i->budget->manager
                        && !frame.budget->lost_kinds && frame.budget->isExpired()) {
                    other = frame.budget;
                    if (frame.budget->isReported()) {
                        break;
                    }
                }
            }
            if (!other) {
                continue;
            }
            if (!i->budget->isOver()) {
                i->budget->setUsedUpBy(other);
            }
            // if another expired budget of the same sandbox already reported SANDBOX-TIMEOUT during this destructor,
            // mark this deletion/release budget reported too so it does not raise a second SANDBOX-TIMEOUT if it
            // also expired (qore#9751, qore#9788)
            if (other->isReported()) {
                i->budget->setReported();
            }
        }
    }
}

QoreSandboxCallBudget* QoreSandboxBudgetStack::findEnding(QoreSandboxCallBudget* budget, bool& superseded) const {
    if (!budget->isExpired()) {
        return nullptr;
    }
    // an unexpired cleanup budget currently on the stack supersedes this expired budget during
    // post-expiry cleanup of an uncontrolled sandbox; if the cleanup budget itself expired on the
    // stack, report the cleanup budget so its exact budget ID is carried (qore#9788)
    if (QoreSandboxCallBudget* cb = budget->getCleanupBudget()) {
        if (hasBudgetOnFrames(cb)) {
            if (!cb->isOver()) {
                superseded = true;
                return nullptr;
            }
            if (cb->isExpired()) {
                return cb;
            }
        }
    }
    return budget;
}

const QoreSandboxCallBudget* QoreSandboxBudgetStack::findExpired(bool* superseded) const {
    if (lost_owner) {
        return qore_sandbox_lost_budget(lost_kinds);
    }
    bool passed_over = false;
    for (const Frame& frame : frames) {
        if (const QoreSandboxCallBudget* budget = findEnding(frame.budget, passed_over)) {
            return budget;
        }
    }
    if (superseded && passed_over) {
        *superseded = true;
    }
    return nullptr;
}

const QoreSandboxCallBudget* QoreSandboxBudgetStack::findExpiredInCleanup(bool& extra) const {
    if (lost_owner) {
        return qore_sandbox_lost_budget(lost_kinds);
    }
    for (const Frame& frame : frames) {
        if (QoreSandboxCallBudget* budget = findEnding(frame.budget, extra)) {
            // code that the sandbox governs has its cleanup budget and no more
            if (qore_cleanup_is_governed(budget->manager) || !budget->cleanupTimeLeft()) {
                return budget;
            }
            extra = true;
        }
    }
    return nullptr;
}

void QoreSandboxRest::find() {
    int64 none = 0;
    if (!getDeadline()) {
        deadline_us.compare_exchange_strong(none, q_get_monotonic_us() + QORE_SANDBOX_REST_US,
            std::memory_order_acq_rel);
    }
}

void QoreSandboxRest::start() {
    if (!reported.exchange(true, std::memory_order_acq_rel)) {
        calls.store(QORE_SANDBOX_REST_CALLS, std::memory_order_relaxed);
        deadline_us.store(q_get_monotonic_us() + QORE_SANDBOX_REST_US, std::memory_order_release);
    }
}

bool QoreSandboxRest::takeCall() {
#ifdef DEBUG
    if (qore_sandbox_dbg_ends_rest()) {
        reset();
    }
#endif
    while (true) {
        find();
        const int64 deadline = getDeadline();
        if (!deadline) {
            // another thread has just ended the rest: it is not used up
            continue;
        }
        int left = calls.load(std::memory_order_relaxed);
        if (left <= 0 || q_get_monotonic_us() >= deadline) {
            return false;
        }
        if (calls.compare_exchange_weak(left, left - 1, std::memory_order_relaxed)) {
            return true;
        }
    }
}

QoreSandboxRest* QoreSandboxBudgetStack::findMemoryRest(const QoreSandboxMemoryAccount* account) const {
    for (const Frame& frame : frames) {
        const QoreSandboxCharge* charge = frame.budget->charge;
        if (charge && std::find(charge->accounts.begin(), charge->accounts.end(), account)
                != charge->accounts.end()) {
            return frame.budget->getMemoryRest();
        }
    }
    return nullptr;
}

template <typename F>
void QoreSandboxBudgetStack::visitTimeRests(bool cleanup, F f) const {
    bool superseded = false;
    for (auto i = frames.begin(), e = frames.end(); i != e; ++i) {
        QoreSandboxCallBudget* budget = findEnding(i->budget, superseded);
        // by call, as in visitMemoryRests(): the budget for the cleanup after a call stands for that call as well
        if (!budget || std::any_of(frames.begin(), i, [this, budget, &superseded](const Frame& f) {
                    return findEnding(f.budget, superseded) == budget;
                })
                || (cleanup && !qore_cleanup_is_governed(budget->manager) && budget->cleanupTimeLeft())) {
            continue;
        }
        QoreSandboxRest* rest = budget->getTimeRest();
        if (rest && !f(rest)) {
            return;
        }
    }
}

bool QoreSandboxBudgetStack::timeRestsReported(bool cleanup) const {
    bool rv = true;
    visitTimeRests(cleanup, [&rv](QoreSandboxRest* rest) {
        return rv = rest->isReported();
    });
    return rv;
}

int64 QoreSandboxBudgetStack::findTimeRests(bool cleanup) const {
    int64 rv = INT64_MAX;
    visitTimeRests(cleanup, [&rv](QoreSandboxRest* rest) {
        rest->find();
        rv = std::min(rv, rest->getDeadline());
        return true;
    });
    return rv;
}

void QoreSandboxBudgetStack::startTimeRests(bool cleanup) const {
    visitTimeRests(cleanup, [](QoreSandboxRest* rest) {
        rest->start();
        return true;
    });
}

bool QoreSandboxBudgetStack::takeTimeRestCall(bool cleanup) const {
    bool rv = true;
    visitTimeRests(cleanup, [&rv](QoreSandboxRest* rest) {
        return rv = rest->takeCall();
    });
    return rv;
}

template <typename F>
void QoreSandboxBudgetStack::visitMemoryRests(F f) const {
    const QoreSandboxCharge* charge = qore_sb_mem.charge;
    if (!charge) {
        return;
    }
    // by call, so that a call with more than one exceeded limit is visited once, and so is a call that goes on in a
    // continuation on its own thread, which has another frame with the same budget
    for (auto i = frames.begin(), e = frames.end(); i != e; ++i) {
        QoreSandboxRest* rest = i->budget->charge ? i->budget->getMemoryRest() : nullptr;
        if (rest && std::none_of(frames.begin(), i, [i](const Frame& f) { return f.budget == i->budget; })
                && std::any_of(charge->accounts.begin(), charge->accounts.end(),
                [this, rest](const QoreSandboxMemoryAccount* account) {
                    return account->isOverLimit() && findMemoryRest(account) == rest;
                }) && !f(rest)) {
            return;
        }
    }
}

bool QoreSandboxBudgetStack::memoryRestsReported(bool no_rest) const {
    bool rv = no_rest;
    visitMemoryRests([&rv](QoreSandboxRest* rest) {
        return rv = rest->isReported();
    });
    return rv;
}

int64 QoreSandboxBudgetStack::getMemoryRestDeadline() const {
    int64 rv = INT64_MAX;
    visitMemoryRests([&rv](QoreSandboxRest* rest) {
        if (const int64 deadline = rest->getDeadline()) {
            rv = std::min(rv, deadline);
        }
        return true;
    });
    return rv;
}

void QoreSandboxBudgetStack::findMemoryRests() const {
    visitMemoryRests([](QoreSandboxRest* rest) {
        rest->find();
        return true;
    });
}

void QoreSandboxBudgetStack::startMemoryRests() const {
    visitMemoryRests([](QoreSandboxRest* rest) {
        rest->start();
        return true;
    });
}

bool QoreSandboxBudgetStack::takeMemoryRestCall() const {
    if (const QoreSandboxCharge* charge = qore_sb_mem.charge) {
        for (const QoreSandboxMemoryAccount* account : charge->accounts) {
            // the rest is for calls that need little more memory
            if (account->isOverLimit() && (account->isFarOverLimit() || !findMemoryRest(account))) {
                return false;
            }
        }
    }
    // without a rest, no limit is exceeded any more
    bool rv = true;
    visitMemoryRests([&rv](QoreSandboxRest* rest) {
        return rv = rest->takeCall();
    });
    return rv;
}

void QoreSandboxBudgetStack::resetMemoryRest(const QoreSandboxCallBudget* budget) {
    QoreSandboxRest* rest = budget->charge ? budget->getMemoryRest() : nullptr;
    // in a trusted build the thread is not charged for the code that called it, whose limits can still be exceeded
    if (rest && rest->getDeadline() && std::none_of(budget->charge->accounts.begin(), budget->charge->accounts.end(),
            [](const QoreSandboxMemoryAccount* account) { return account->isOverLimit(); })) {
        rest->reset();
    }
}

void QoreSandboxBudgetStack::resetMemoryRests() const {
    for (const Frame& frame : frames) {
        resetMemoryRest(frame.budget);
    }
}

QoreSandboxCallBudget* QoreSandboxBudgetStack::findCPUBudget() const {
    for (auto i = frames.rbegin(), e = frames.rend(); i != e; ++i) {
        if (i->budget->limits.hasCpuLimit()) {
            return i->budget;
        }
    }
    return nullptr;
}

bool QoreSandboxBudgetStack::hasStackBudget() const {
    for (size_t i = firstOwnFrame(); i < frames.size(); ++i) {
        const Frame& frame = frames[i];
        if (frame.budget && frame.budget->limits.stack_bytes > 0) {
            return true;
        }
    }
    return false;
}

void QoreSandboxBudgetStack::tightenLimitCaps(QoreSandboxCallLimits& caps) const {
    for (size_t i = firstOwnFrame(); i < frames.size(); ++i) {
        if (const QoreSandboxCallBudget* budget = frames[i].budget) {
            caps.tighten(budget->limits);
        }
    }
    // a call whose limits could not be recorded enforces them by failing (see lose()); they cap as well
    if (lost_owner) {
        caps.tighten(lost_limits);
    }
}

bool QoreSandboxBudgetStack::getOuterStackLimit(size_t& limit) const {
    // the outermost frame that tightened the limit saved the thread's own
    for (const Frame& frame : frames) {
        if (frame.applied_stack_limit) {
            limit = frame.saved_stack_limit;
            return true;
        }
    }
    return false;
}

int64 QoreSandboxBudgetStack::findStackLimit(size_t limit) const {
    for (const Frame& frame : frames) {
        if (frame.applied_stack_limit && frame.applied_stack_limit == limit) {
            return frame.budget->limits.stack_bytes;
        }
    }
    return 0;
}

//! Returns true if the code of \a pgm runs in an entry into the sandbox \a sm: in its own one, or it has none
static bool qore_program_runs_in_entry(QoreProgram* pgm, const QoreSandboxManager* sm) {
    qore_program_private* pp = qore_program_private::get(*pgm);
    if (!pp->hasSandboxManager()) {
        return true;
    }
    QoreSandboxManager* own_ptr;
    QoreSandboxManager* creator_ptr;
    pp->getSandboxManagerRefs(own_ptr, creator_ptr);
    ReferenceHolder<QoreSandboxManager> own(own_ptr, nullptr);
    ReferenceHolder<QoreSandboxManager> creator(creator_ptr, nullptr);
    return qore_sandbox_is_caller(*own, sm) || qore_sandbox_is_caller(*creator, sm);
}

void QoreSandboxBudgetStack::joinEntry(const void* owner, const void* call, const QoreSandboxManager* own,
        const QoreSandboxManager* creator) {
    // the frames above those that are not a part of the current code (firstOwnFrame())
    const size_t first = firstOwnFrame();
    size_t entry = frames.size();
    while (entry > first && frames[entry - 1].owner == owner) {
        --entry;
    }
    if (entry == frames.size()) {
        // the thread was in all sandboxes of the Program already
        return;
    }
    if (entry == first || frames[entry - 1].owner != call || frames[entry - 1].attached) {
        return;
    }
    const QoreSandboxCallBudget* below = frames[entry - 1].budget;
    if (below->carrier || (!qore_sandbox_is_caller(own, below->manager)
        && !qore_sandbox_is_caller(creator, below->manager))) {
        return;
    }
    for (size_t i = entry; i < frames.size(); ++i) {
        // nothing has captured the budgets that this entry started yet
        if (!frames[i].attached && !frames[i].shared) {
            frames[i].budget->entry_id = below->entry_id;
        }
    }
}

void QoreSandboxBudgetStack::separateEntries(const void* owner) {
    for (auto i = frames.rbegin(), e = frames.rend(); i != e && i->owner == owner; ++i) {
        // a budget that was attached is shared already
        if (!i->attached && !i->shared) {
            i->budget->entry_id = qore_sandbox_entry_count.fetch_add(1, std::memory_order_relaxed) + 1;
        }
    }
}

void QoreSandboxBudgetStack::noteDestructorEntry(const void* owner) {
    unsigned depth = q_object_destructor_depth();
    assert(depth);
    for (auto i = frames.rbegin(), e = frames.rend(); i != e && i->owner == owner; ++i) {
        i->destructor_depth = depth - 1;
        i->destructor = true;
    }
}

bool QoreSandboxBudgetStack::isSameEntry(const Frame& below, const Frame& above) {
    // the entries that one destructor makes: into the sandbox of the code that created the object, and into the
    // Program of the class
    if (above.destructor && below.destructor && above.destructor_depth == below.destructor_depth) {
        return true;
    }
    const bool same_id = above.budget->entry_id && above.budget->entry_id == below.budget->entry_id;
    if (above.owner == below.owner) {
        // a continuation attaches the budgets of all calls of the thread that started it: the number tells them apart
        return same_id || !above.continued;
    }
    // a call of a Program's method and the entry that it makes (see joinEntry()); a budget that was started before can
    // be attached by different calls, or be that of the call of a trusted build (see enterInBuild())
    return same_id && !above.attached && !above.shared;
}

size_t QoreSandboxBudgetStack::findTopEffectiveFrame(size_t first) const {
    assert(first < frames.size());
    size_t top = frames.size() - 1;
    // A Rule 3 cleanup budget (and any companion memory-only budget tied to it) is passed over only if the expired
    // budget b1 that it belongs to is on a frame below it (at index >= first); otherwise it stands as an entry of
    // its own (qore#9788).
    while (top > first) {
        uint64_t cb_id = frames[top].budget->cleanupBudgetId();
        if (!cb_id) {
            break;
        }
        bool has_parent = false;
        for (size_t i = first; i < top; ++i) {
            const QoreSandboxCallBudget* cb = frames[i].budget->getCleanupBudget();
            if (cb && cb->getId() == cb_id) {
                has_parent = true;
                break;
            }
        }
        if (!has_parent) {
            break;
        }
        --top;
    }
    return top;
}

size_t QoreSandboxBudgetStack::findInnermostEntry(size_t first, size_t top) const {
    assert(first <= top && top < frames.size());
    size_t entry = top;
    while (entry > first && isSameEntry(frames[entry - 1], frames[entry])) {
        --entry;
    }
    return entry;
}

bool QoreSandboxBudgetStack::getExitBlockStepLimit(QoreProgram* running, size_t current, size_t& limit,
        bool destructor) const {
    // the init closure of a module is not a part of the entries below its floor
    size_t first = firstOwnFrame();
    // the first one that tightened the limit saved the thread's own
    const Frame* outer = nullptr;
    for (size_t i = first; i < frames.size(); ++i) {
        if (frames[i].applied_stack_limit) {
            outer = &frames[i];
            break;
        }
    }
    const bool in_force = outer && outer->saved_stack_limit != current;
    // the first frame of the innermost entry, if its limits do not hold; none otherwise
    size_t entry = frames.size();
    if (first < frames.size() && (in_force || destructor)) {
        // an entry has a frame for each sandbox that governs the Program (its own one and that of the code that
        // created it, and each member of a composition), and the frame that the call of the Program's method made
        // (see joinEntry()): the last one that tightened the limit has it.
        // Pass over cleanup frames whose expired parent budget is on a frame below them in all three checks below.
        const size_t top = findTopEffectiveFrame(first);
        const size_t innermost_entry = findInnermostEntry(first, top);
        const Frame* innermost = nullptr;
        bool carrier = false;
        for (size_t n = top + 1; n > innermost_entry; --n) {
            const Frame& frame = frames[n - 1];
            if (frame.budget->carrier) {
                carrier = true;
                break;
            }
            if (!innermost && frame.applied_stack_limit) {
                innermost = &frame;
            }
        }
        if (in_force) {
            if (carrier || !innermost || innermost->applied_stack_limit != current
                // code of another sandbox, which the thread was in before: the limit is not that of its own call
                || (running && !qore_program_runs_in_entry(running, innermost->budget->getManager()))) {
                return false;
            }
            entry = innermost_entry;
        } else if (!carrier && (!running || qore_program_runs_in_entry(running, frames[top].budget->getManager()))) {
            entry = innermost_entry;
        }
    }
    // ... but the loader's code that it calls is
    for (size_t i = first; i < frames.size(); ++i) {
        if (frames[i].budget->caller_carrier) {
            first = 0;
            break;
        }
    }
    for (size_t i = first; i < entry; ++i) {
        if (frames[i].own_stack_limit) {
            limit = qore_sandbox_tighter_stack(limit, frames[i].own_stack_limit);
        }
    }
    return true;
}

void QoreSandboxBudgetStack::raise(const QoreSandboxCallBudget* budget, ExceptionSink* xsink,
        const char* operation) const {
    assert(budget);
    if (budget->lost_kinds) {
        raiseLost(xsink, operation);
        return;
    }
    budget->setReported();
    // a budget without a time limit was used up with the limit of another one, which the exception names
    const QoreSandboxCallBudget* by = budget->used_up_by.load(std::memory_order_acquire);
    const QoreSandboxCallLimits& limits = (by ? by : budget)->limits;
    unsigned kind = by ? by->expired_kind : (budget->isExpired() ? budget->expired_kind
        : budget->used_up_kind.load(std::memory_order_relaxed));
    if (!kind) {
        kind = limits.wall_time_ms > 0 || !limits.hasCpuLimit() ? QSB_LIMIT_WALL_TIME
            : (limits.cpu_time_ms > 0 ? QSB_LIMIT_CPU_TIME : QSB_LIMIT_CPU_PERIOD);
    }
    const QoreException* prev_tail = qore_es_private::getTail(xsink);
    ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
    if (kind == QSB_LIMIT_CPU_PERIOD) {
        arg->setKeyValue("cpu_period_limit", limits.cpu_period_limit_ms, xsink);
        arg->setKeyValue("cpu_period", limits.cpu_period_ms, xsink);
        xsink->raiseExceptionArg("SANDBOX-TIMEOUT", arg.release(), new QoreStringNodeMaker("%s: the sandbox CPU "
            "time limit of " QLLD " ms in " QLLD " ms was exceeded", operation, limits.cpu_period_limit_ms,
            limits.cpu_period_ms));
    } else if (kind == QSB_LIMIT_CPU_TIME) {
        arg->setKeyValue("cpu_time_limit", limits.cpu_time_ms, xsink);
        xsink->raiseExceptionArg("SANDBOX-TIMEOUT", arg.release(), new QoreStringNodeMaker("%s: the sandbox CPU "
            "time limit of " QLLD " ms was exceeded", operation, limits.cpu_time_ms));
    } else {
        assert(kind == QSB_LIMIT_WALL_TIME);
        arg->setKeyValue("wall_time_limit", limits.wall_time_ms, xsink);
        xsink->raiseExceptionArg("SANDBOX-TIMEOUT", arg.release(), new QoreStringNodeMaker("%s: the sandbox wall time "
            "limit of " QLLD " ms was exceeded", operation, limits.wall_time_ms));
    }
    qore_es_private::markSandboxTimeoutException(xsink, budget->getId(), prev_tail);
}

void QoreSandboxBudgetStack::raiseLost(ExceptionSink* xsink, const char* operation) const {
    assert(lost_owner && lost_kinds);
    // the exception names exactly the limits that cannot be enforced, with their values where they are known; the
    // argument has the keys of the configuration (SandboxConfigInfo), with no value where it is not known
    struct LimitDesc {
        unsigned kind;
        const char* name;
        const char* key;
        int64 value;
        const char* unit;
    };
    const LimitDesc limits[] = {
        {QSB_LIMIT_WALL_TIME, "the sandbox wall time limit", "wall_time_limit", lost_limits.wall_time_ms, "ms"},
        {QSB_LIMIT_CPU_TIME, "the sandbox CPU time limit", "cpu_time_limit", lost_limits.cpu_time_ms, "ms"},
        {QSB_LIMIT_CPU_PERIOD, "the sandbox CPU time limit for each period", "cpu_period_limit",
            lost_limits.cpu_period_limit_ms, "ms"},
        {QSB_LIMIT_STACK, "the sandbox stack size limit", "max_stack_size", lost_limits.stack_bytes, "bytes"},
        {QSB_LIMIT_MEMORY, "the sandbox memory limit", "memory_limit", lost_limits.memory_bytes, "bytes"},
    };
    unsigned count = 0;
    for (const LimitDesc& limit : limits) {
        if (lost_kinds & limit.kind) {
            ++count;
        }
    }
    ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
    SimpleRefHolder<QoreStringNode> desc(new QoreStringNodeMaker("%s: ", operation));
    unsigned done = 0;
    for (const LimitDesc& limit : limits) {
        if (!(lost_kinds & limit.kind)) {
            continue;
        }
        if (done) {
            desc->concat(done == count - 1 ? " and " : ", ");
        }
        desc->concat(limit.name);
        if (limit.value) {
            desc->sprintf(" of " QLLD " %s", limit.value, limit.unit);
            arg->setKeyValue(limit.key, limit.value, xsink);
        } else {
            arg->setKeyValue(limit.key, QoreValue(), xsink);
        }
        ++done;
    }
    if (lost_kinds & QSB_LIMIT_CPU_PERIOD) {
        arg->setKeyValue("cpu_period", lost_limits.cpu_period_ms ? QoreValue(lost_limits.cpu_period_ms)
            : QoreValue(), xsink);
    }
    desc->sprintf(" cannot be enforced for this call: the resources to track %s could not be allocated",
        count > 1 ? "them" : "it");
    xsink->raiseExceptionArg("SANDBOX-ERROR", arg.release(), desc.release());
}

void QoreSandboxBudgetStack::raiseStackLimit(ExceptionSink* xsink, int64 bytes) {
    ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
    arg->setKeyValue("max_stack_size", bytes, xsink);
    xsink->raiseExceptionArg("STACK-LIMIT-EXCEEDED", arg.release(), new QoreStringNodeMaker("this thread's stack has "
        "exceeded the sandbox stack size limit of " QLLD " bytes", bytes));
}
