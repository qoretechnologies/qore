/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSandboxLimits.h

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

#ifndef _QORE_INTERN_QORESANDBOXLIMITS_H
#define _QORE_INTERN_QORESANDBOXLIMITS_H

#include <atomic>
#include <cstdint>
#include <ctime>
#include <map>
#include <vector>

#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreWatchdog.h"

class QoreSandboxManager;
class ExceptionSink;
class QoreProgramDeletionBudgetScope;
class QoreSandboxCallBudget;
class QoreSandboxMemoryAccount;

//! a per-call limit: the wall-time limit (see QoreSandboxManager::setWallTimeLimit())
constexpr unsigned QSB_LIMIT_WALL_TIME = (1u << 0);
//! a per-call limit: the stack size limit (see QoreSandboxManager::setMaxStackSize())
constexpr unsigned QSB_LIMIT_STACK = (1u << 1);
//! a per-call limit: the CPU time limit (see QoreSandboxManager::setCPUTimeLimit())
constexpr unsigned QSB_LIMIT_CPU_TIME = (1u << 2);
//! a limit charged by a call: the memory limit of its sandbox (see QoreSandboxManager::setMemoryLimit())
constexpr unsigned QSB_LIMIT_MEMORY = (1u << 3);
//! a per-call limit: the CPU time limit for each period (see QoreSandboxManager::setCPUPeriodLimit())
constexpr unsigned QSB_LIMIT_CPU_PERIOD = (1u << 4);
//! all limits that a call can enforce
constexpr unsigned QSB_LIMIT_ALL = QSB_LIMIT_WALL_TIME | QSB_LIMIT_STACK | QSB_LIMIT_CPU_TIME | QSB_LIMIT_MEMORY
    | QSB_LIMIT_CPU_PERIOD;

//! the lowest CPU time limit for each period that SandboxManager::setCPUPeriodLimit() takes, in milliseconds
constexpr int64 QSB_MIN_CPU_PERIOD_LIMIT_MS = 10;
//! the shortest period that SandboxManager::setCPUPeriodLimit() takes, in milliseconds
constexpr int64 QSB_MIN_CPU_PERIOD_MS = 100;

//! The limits of a call into a sandbox; 0 for a limit that is not set
struct QoreSandboxCallLimits {
    //! the wall-time limit in milliseconds
    int64 wall_time_ms = 0;
    //! the CPU-time limit in milliseconds
    int64 cpu_time_ms = 0;
    //! the CPU-time limit for each period in milliseconds
    int64 cpu_period_limit_ms = 0;
    //! the length of the periods in milliseconds; set if and only if cpu_period_limit_ms is
    int64 cpu_period_ms = 0;
    //! the stack limit in bytes
    int64 stack_bytes = 0;
    //! the memory limit in bytes
    int64 memory_bytes = 0;

    DLLLOCAL QoreSandboxCallLimits() = default;

    //! The limits that \a sm reports: for a composition, the tightest limit of its members of each kind
    DLLLOCAL explicit QoreSandboxCallLimits(const QoreSandboxManager& sm);

    //! Returns the limits that are set (QSB_LIMIT_*)
    DLLLOCAL unsigned kinds() const {
        return (wall_time_ms > 0 ? QSB_LIMIT_WALL_TIME : 0) | (cpu_time_ms > 0 ? QSB_LIMIT_CPU_TIME : 0)
            | (cpu_period_limit_ms > 0 ? QSB_LIMIT_CPU_PERIOD : 0) | (stack_bytes > 0 ? QSB_LIMIT_STACK : 0)
            | (memory_bytes > 0 ? QSB_LIMIT_MEMORY : 0);
    }

    //! Returns true if the CPU time of the call is measured
    DLLLOCAL bool hasCpuLimit() const {
        return cpu_time_ms > 0 || cpu_period_limit_ms > 0;
    }

    //! Sets each limit to that of \a other if that is tighter
    DLLLOCAL void tighten(const QoreSandboxCallLimits& other);

    //! Combines the limit for each period with another one: the lower limit with the longer period
    /** Of two such limits, neither has to be tighter than the other; the combination is at least as tight as both
    */
    DLLLOCAL void tightenCpuPeriod(int64 limit_ms, int64 period_ms);
};

//! Returns true if the manager of a budget, \a manager, is \a sm or one of its constituents
DLLLOCAL bool qore_sandbox_budget_of(const QoreSandboxManager* manager, const QoreSandboxManager* sm);

//! The CPU time of a running call; see qore_sandbox_get_call_cpu_times()
struct QoreSandboxCallCpuTime {
    //! the TID of the thread that entered the sandbox
    int tid;
    //! the number of threads that run the call now
    int threads;
    //! the CPU time in nanoseconds that the call has used, also in threads that have ended
    int64 used_ns;
    //! the CPU time in nanoseconds that the call has used in its present period, or -1 without a limit for periods
    int64 period_used_ns;
};

//! Returns the CPU time of the running calls into \a sm (for a composition: into its members) with a CPU-time limit
/** May throw std::bad_alloc
*/
DLLLOCAL void qore_sandbox_get_call_cpu_times(const QoreSandboxManager& sm, std::vector<QoreSandboxCallCpuTime>& out);

//! The time in microseconds that the cleanup of trusted code has after the wall or CPU time limit of a call has run
//! out, or after an interrupt of a sandbox (see "Cleanup after a limit" in design/sandbox-resource-limits.md)
/** One time for all cleanups of a call, on all its threads; it starts with the first check for cancellation that a
    cleanup makes after the limit has run out.  Long enough for the rollback or commit of a distant database.
    QORE_SANDBOX_CLEANUP_BYTES is the memory that they may use beyond a memory limit
*/
constexpr int64_t QORE_SANDBOX_CLEANUP_TIME_US = 5 * 1000 * 1000;

//! The CPU clock of a thread, which other threads can read; see QoreSandboxCallBudget
/** Linux and the BSDs: pthread_getcpuclockid(); macOS: the thread's Mach port and thread_info().  Where neither is
    available, init() fails and a call with a CPU-time limit fails closed.
*/
class QoreThreadCpuClock {
public:
    //! Sets the clock to the current thread's clock; returns 0 for OK, -1 if this platform has no thread CPU clock
    DLLLOCAL int init();

    //! Reads the thread's CPU time in nanoseconds; returns -1 on error (for example after the thread has ended)
    DLLLOCAL int64 read() const;

    //! Reads the calling thread's CPU time in nanoseconds; returns -1 if unsupported or on error
    DLLLOCAL static int64 readCurrentThreadNs();

    //! Releases the resources of an initialized clock
    DLLLOCAL void release();

private:
    //! the platform's handle of the clock (a clockid_t, or a Mach thread port), 0 if not initialized
    /** Not typed by platform: the layout of the class must not depend on the configuration macros, which a file
        including this header may not have seen
    */
    uint64_t handle = 0;
};

//! Populates \a out with @ref Qore::ThreadCpuTimeInfo hashes for every OS thread in the current process
//! Returns 0 on success, -1 on error (raising \c UNSUPPORTED-OPERATION-ERROR on unsupported platforms)
DLLLOCAL int qore_get_process_thread_cpu_times(QoreListNode* out, ExceptionSink* xsink);

//! Returns the static budget that marks a continuation of a call whose limits cannot be enforced
/** @param kinds the limits that cannot be enforced (@ref QSB_LIMIT_WALL_TIME, @ref QSB_LIMIT_CPU_TIME,
    @ref QSB_LIMIT_STACK); not 0

    See QoreSandboxBudgetStack: a call whose budget could not be recorded fails closed.
*/
DLLLOCAL QoreSandboxCallBudget* qore_sandbox_lost_budget(unsigned kinds);

//! The calls of user code that sandboxed code can still make once a limit of its call is exceeded
/** One rest for the whole call until the limit is reported, and one more for the cleanup after the report: it is not
    renewed when the exception is caught, nor for each block or thread; see "Calls after an exceeded limit" in
    design/sandbox-resource-limits.md
*/
static constexpr int QORE_SANDBOX_REST_CALLS = 1000;

//! The time in microseconds after which the rest ends, if calls are left
static constexpr int64 QORE_SANDBOX_REST_US = 1000000;

//! The rest of calls and time that sandboxed code has once a limit is exceeded or an interrupt is pending
/** It starts when a call finds the limit, so that the next call, which can be the one that releases a lock, is made
    before any report, and starts anew once, with the first report, for the cleanup.  See "Calls after an exceeded
    limit" in design/sandbox-resource-limits.md
*/
class QoreSandboxRest {
public:
    //! Starts the rest unless it has started: a call has found the limit
    DLLLOCAL void find();

    //! Starts the rest anew for the cleanup: the limit is reported; only the first report counts
    DLLLOCAL void start();

    //! Returns the monotonic time in microseconds at which the rest ends, or 0 before it has started
    DLLLOCAL int64 getDeadline() const {
        return deadline_us.load(std::memory_order_acquire);
    }

    //! Returns true once the limit has been reported
    DLLLOCAL bool isReported() const {
        return reported.load(std::memory_order_acquire);
    }

    //! Takes a call of user code from the rest; returns false if nothing is left of it
    /** Starts the rest if it has not started: the limit can have ended since the caller looked for limits, and another
        thread can have ended the rest since then, as the limit is not exceeded any more
    */
    DLLLOCAL bool takeCall();

    //! Ends the rest: the limit is no longer exceeded
    DLLLOCAL void reset() {
        if (getDeadline()) {
            calls.store(QORE_SANDBOX_REST_CALLS, std::memory_order_relaxed);
            reported.store(false, std::memory_order_relaxed);
            deadline_us.store(0, std::memory_order_release);
        }
    }

private:
    //! the monotonic time at which the rest ends, or 0 before it has started
    std::atomic<int64> deadline_us{0};
    //! the calls of user code that are left
    std::atomic<int> calls{QORE_SANDBOX_REST_CALLS};
    //! true once the limit has been reported
    std::atomic<bool> reported{false};
};

//! The budget of one call into a sandbox with a wall-time, CPU-time or stack limit
/** Created when a thread enters a sandbox manager with a per-call limit that has no budget on the thread yet, and
    shared by everything the call continues on other threads (threads it starts, pool tasks, async I/O operations).
    With a wall-time or CPU-time limit, the process-wide watchdog expires it at its deadline or when the CPU time of
    its threads reaches the limit, and sets the sandbox limit bit of every attached thread; the stack limit is applied
    by each thread from the stack position where it attaches.  See design/sandbox-resource-limits.md.

    The watchdog's event map does not hold a reference: the last dereference removes the budget from the map, and
    the watchdog only acts on a budget that it could reference with tryRef() (see QoreTimedEvent).
*/
class QoreSandboxCallBudget : public QoreTimedEvent {
public:
    //! Creates a budget with one reference; the deadline is now + limits.wall_time_ms; references the manager
    /** @param manager the manager whose limits the budget enforces
        @param limits the limits of the sandbox when the call started
        @param charge the charge of the call's memory (the budget takes over its reference), or nullptr
    */
    DLLLOCAL QoreSandboxCallBudget(QoreSandboxManager* manager, const QoreSandboxCallLimits& limits,
            QoreSandboxCharge* charge);

    DLLLOCAL QoreSandboxCallBudget(const QoreSandboxCallBudget&) = delete;
    DLLLOCAL QoreSandboxCallBudget& operator=(const QoreSandboxCallBudget&) = delete;

    DLLLOCAL void ref() {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    //! References the budget unless its last reference is gone; returns true if referenced
    DLLLOCAL bool tryRef();

    //! Dereferences the budget; the last dereference unschedules and deletes it
    DLLLOCAL void deref();

    //! The manager whose limit this budget enforces
    DLLLOCAL const QoreSandboxManager* getManager() const {
        return manager;
    }

    //! The limit in milliseconds that the budget was created with
    DLLLOCAL int64 getLimitMs() const {
        return limits.wall_time_ms;
    }

    //! The stack limit in bytes that the budget was created with, 0 for none
    DLLLOCAL int64 getStackBytes() const {
        return limits.stack_bytes;
    }

    //! The CPU-time limit in milliseconds that the budget was created with, 0 for none
    DLLLOCAL int64 getCPULimitMs() const {
        return limits.cpu_time_ms;
    }

    //! Returns true if the budget has a wall-time or CPU-time limit, which the watchdog enforces
    DLLLOCAL bool isTimed() const {
        return limits.wall_time_ms > 0 || limits.hasCpuLimit();
    }

    //! Returns true if the deadline has passed (set by the watchdog)
    DLLLOCAL bool isExpired() const {
        return expired.load(std::memory_order_acquire);
    }

    //! Returns the rest of the call after its time limit was exceeded
    /** A static budget, which marks a call whose limits cannot be enforced, has none (nullptr): it is shared by all of
        them
    */
    DLLLOCAL QoreSandboxRest* getTimeRest() const {
        return lost_kinds ? nullptr : &time_rest;
    }

    //! Returns the rest of the call after its memory limit was exceeded; it ends when the use is within the limit again
    DLLLOCAL QoreSandboxRest* getMemoryRest() const {
        return lost_kinds ? nullptr : &memory_rest;
    }

    //! Returns true if the cleanup of trusted code can go on although the budget has expired
    /** The first call starts the time that all cleanups of the call share (QORE_SANDBOX_CLEANUP_TIME_US), and the
        watchdog wakes the waits of the budget's threads at its end.  Always false if the budget marks limits that
        cannot be enforced, or if the watchdog cannot be used
    */
    DLLLOCAL bool cleanupTimeLeft();

    //! Records that the code that ran under this budget ended with the time of another budget of the same sandbox, so
    //! that no other code of the sandbox runs under this one (qore#9751)
    /** Belongs to the budget, as several deletions can share it.  The code that runs under it already is not stopped.
        @param kind the limit kind (@ref QSB_LIMIT_WALL_TIME, @ref QSB_LIMIT_CPU_TIME or @ref QSB_LIMIT_CPU_PERIOD)
        that expired on the other budget, so raise() can report the right limit if called on a used-up budget
        (qore#9788)
    */
    DLLLOCAL void setUsedUp(unsigned kind) {
        used_up_kind.store(kind, std::memory_order_relaxed);
        used_up.store(true, std::memory_order_release);
    }

    //! As setUsedUp(), with the other budget that has expired
    /** A budget without a time limit has no second budget of its own: it shares the one of \a other then, so that the
        cleanup of the objects that are left has an end that is certain (see getCleanupBudget())
    */
    DLLLOCAL void setUsedUpBy(QoreSandboxCallBudget* other);

    //! Returns true if the budget has expired or is used up (see setUsedUp())
    DLLLOCAL bool isOver() const {
        return isExpired() || used_up.load(std::memory_order_acquire);
    }

    //! Returns the process-unique monotonic ID of this budget (never 0, never reused; qore#9788)
    DLLLOCAL uint64_t getId() const {
        return id;
    }

    //! Returns true if allocating the one-time cleanup budget failed (refuse post-expiry operations; qore#9788)
    DLLLOCAL bool isCleanupAllocFailed() const {
        // a budget that was used up with another one has the cleanup budget of that one
        const QoreSandboxCallBudget* by = used_up_by.load(std::memory_order_acquire);
        return (by ? by : this)->cleanup_alloc_failed.load(std::memory_order_acquire);
    }

    //! Returns the remaining time in microseconds for a timed or lost wall/CPU budget, or -1 if untimed
    /** The CPU-time limit for each period does not count, as it starts again with each period, unless it could not be
        recorded or has ended the call: the remaining time is 0 then
    */
    DLLLOCAL int64 remainingTimeUs() const;

    //! Records that this budget's expiration has been reported to a caller (qore#9788)
    DLLLOCAL void setReported() const {
        reported.store(true, std::memory_order_relaxed);
    }

    //! Returns true if this budget's expiration has already been reported (qore#9788)
    DLLLOCAL bool isReported() const {
        return reported.load(std::memory_order_acquire);
    }

    //! Atomically marks this budget as reported; returns true if this call was the first to mark it (qore#9788)
    DLLLOCAL bool tryMarkReported() const {
        return !reported.exchange(true, std::memory_order_acq_rel);
    }

    //! Returns true if this budget is a one-time post-expiry cleanup budget (qore#9788)
    DLLLOCAL bool isCleanup() const {
        return is_cleanup;
    }

    //! Returns the process-unique ID of the Rule 3 cleanup budget this frame represents (its own id if is_cleanup,
    //! or the cleanup budget's id if a companion memory-only budget), or 0 for ordinary frames (qore#9788)
    DLLLOCAL uint64_t cleanupBudgetId() const {
        return is_cleanup ? id : cleanup_for_id;
    }

    //! Returns the one-time cleanup budget for this budget if already created, or nullptr (qore#9788)
    /** That of another budget for one that has no time limit and was used up with the other one (setUsedUpBy())
    */
    DLLLOCAL QoreSandboxCallBudget* getCleanupBudget() const {
        if (QoreSandboxCallBudget* by = used_up_by.load(std::memory_order_acquire)) {
            return by->is_cleanup ? by : by->cleanup_budget.load(std::memory_order_acquire);
        }
        return cleanup_budget.load(std::memory_order_acquire);
    }

    //! Returns or lazily creates the one-time cleanup budget for an uncontrolled sandbox (qore#9788)
    /** Returns nullptr if this budget is itself a cleanup budget, is a lost-budget marker, has no time limits (and was
        not used up with another budget, whose cleanup budget it shares, see setUsedUpBy()), or its manager is a
        restricted sandbox (!getUncontrolledApiPolicy()).
        @param created if non-null, set to true if this call created the cleanup budget (so the caller must
        schedule it with QoreSandboxBudgetTimer::attach(..., true))
    */
    DLLLOCAL QoreSandboxCallBudget* getOrCreateCleanupBudget(bool* created = nullptr) const;

    //! References the budget for the watchdog; see QoreTimedEvent
    DLLLOCAL bool tryRefEvent() override {
        return tryRef();
    }

    //! Dereferences the budget for the watchdog; see QoreTimedEvent
    DLLLOCAL void derefEvent() override {
        deref();
    }

    //! Dereferences the budget for the watchdog unless the reference is its last; see QoreTimedEvent
    DLLLOCAL bool derefEventNotLast() override {
        return derefNotLast(refs);
    }

    //! Expires the budget at its deadline, or measures the CPU time of its threads; for an expired budget, the end
    //! of the time of the call's cleanups (cleanupTimeLeft()); see QoreTimedEvent
    DLLLOCAL int64 onEvent(int64 now) override;

    //! Sets the sandbox limit bit of the threads of a budget that onEvent() expired, and ends their waits; see
    //! QoreTimedEvent
    DLLLOCAL void fireEvent() override;

    //! Keeps the CPU time of the call for the child, which cannot read the clocks of the parent's threads
    DLLLOCAL void beforeFork() override;

    //! Makes the CPU time of the call that of the forking thread and what the call used before the fork
    DLLLOCAL void afterFork(int tid) override;

private:
    friend class QoreSandboxBudgetTimer;
    friend class QoreSandboxBudgetStack;
    friend QoreSandboxCallBudget* qore_sandbox_lost_budget(unsigned kinds);

    //! the reference count
    std::atomic<int> refs{1};
    //! the manager (referenced), or nullptr for the static budget that marks an unenforceable call
    QoreSandboxManager* manager;
    //! the limits of the sandbox when the call started
    const QoreSandboxCallLimits limits;
    //! the charge of the call's memory (referenced), or nullptr if the call has no memory limit of its own
    QoreSandboxCharge* charge;
    //! the monotonic deadline (q_get_monotonic_us())
    int64 deadline_us;
    //! true once the deadline has passed or the CPU time is used up; set under the watchdog lock
    std::atomic<bool> expired{false};
    //! the monotonic end of the time of the call's cleanups, 0 if it has not started; set under the watchdog lock
    std::atomic<int64> cleanup_deadline_us{0};
    //! the limit that expired the budget (@ref QSB_LIMIT_WALL_TIME, @ref QSB_LIMIT_CPU_TIME or
    //! @ref QSB_LIMIT_CPU_PERIOD); set before expired
    unsigned expired_kind = 0;
    //! the limit kind recorded when setUsedUp() is called (@ref QSB_LIMIT_WALL_TIME, @ref QSB_LIMIT_CPU_TIME or
    //! @ref QSB_LIMIT_CPU_PERIOD; qore#9788)
    std::atomic<unsigned> used_up_kind{0};
    //! true once the budget is used up without having expired (see setUsedUp()); other threads can hold the budget
    std::atomic<bool> used_up{false};
    //! the budget with a time limit, or the cleanup budget, with which this one was used up (referenced); set once, and
    //! only if this budget has no time limit
    std::atomic<QoreSandboxCallBudget*> used_up_by{nullptr};
    //! process-unique monotonic ID of this budget (never 0, never reused; qore#9788)
    uint64_t id = 0;
    //! true once this budget's expiration has been reported via SANDBOX-TIMEOUT (qore#9788)
    mutable std::atomic<bool> reported{false};
    //! one-time post-expiry cleanup budget owned by this budget (referenced; qore#9788)
    mutable std::atomic<QoreSandboxCallBudget*> cleanup_budget{nullptr};
    //! true if allocating cleanup_budget failed (fails closed by refusing post-expiry operations; qore#9788)
    mutable std::atomic<bool> cleanup_alloc_failed{false};
    //! true if this budget is itself a one-time cleanup budget (qore#9788)
    bool is_cleanup = false;
    //! non-zero on the companion memory-only budget installed alongside a Rule 3 cleanup budget: stores b2->getId()
    //! (process-unique and never reused), so the identity stays sound even if b2 is later freed (qore#9788)
    uint64_t cleanup_for_id = 0;
    //! true for the budget that carries the charge of an entry into a sandbox in a trusted build (see
    //! QoreSandboxBudgetStack::enterInBuild()); set before the budget is shared
    bool carrier = false;
    //! true for a carrier of the caller's code: the code that it runs is the caller's call as well
    bool caller_carrier = false;
    //! true for a carrier of the build's own entry of a sandbox of the Program that created the capability
    bool build_own_carrier = false;
    //! the number of the entry that started the budget: that of all budgets started by the same one, 0 for none
    /** Set before the budget is shared.  A continuation attaches the budgets of all calls of the thread that started
        it at once, and knows by this number which of them were one entry (QoreSandboxBudgetStack::findInnermostEntry())
    */
    uint64_t entry_id = 0;

    //! a thread attached to the budget; guarded by the watchdog lock
    struct Attachment {
        //! the thread's TID
        int tid;
        //! the number of times the thread is attached (a thread can continue a call that it is already running)
        int count;
        //! the thread's CPU clock (with a CPU-time limit only)
        QoreThreadCpuClock clock;
        //! the thread's CPU time in nanoseconds when it attached (with a CPU-time limit only)
        int64 baseline_ns;
    };
    //! the threads attached to the budget; guarded by the watchdog lock
    std::vector<Attachment> attachments;
    //! the CPU time in nanoseconds that threads used under the budget before they detached; watchdog lock
    int64 cpu_used_ns = 0;
    //! the CPU time in nanoseconds that the call had used when the process last forked; watchdog lock
    int64 fork_used_ns = 0;

    //! What the watchdog knows from its last look at the CPU time of the call; guarded by the watchdog lock
    struct CpuLook {
        //! the time of the look, or 0 before the first one
        int64 time_us = 0;
        //! the CPU time that the call had used then
        int64 used_ns = 0;
        //! the most threads that were attached at once since then
        size_t max_threads = 0;
        //! true if a thread was attached since then
        bool joined = false;
    };
    CpuLook last_look;
    //! the start of the present period (with a limit for each period only); watchdog lock
    int64 period_start_us = 0;
    //! the CPU time that the call had used at the start of the present period; watchdog lock
    int64 period_start_used_ns = 0;
    //! the TID of the thread that entered the sandbox (with a CPU-time limit only); watchdog lock
    int entry_tid = 0;
    //! the calls into the same sandbox whose CPU time is measured (QoreSandboxMemoryAccount::cpu_calls); watchdog lock
    QoreSandboxCallBudget* cpu_calls_prev = nullptr;
    QoreSandboxCallBudget* cpu_calls_next = nullptr;
    //! true if the budget is in that list; watchdog lock
    bool in_cpu_calls = false;

    //! the TIDs of the attached threads when onEvent() expired the budget, for fireEvent(); only used by the
    //! watchdog thread
    std::vector<int> fire_tids;
    //! for a static budget marking a call whose limits cannot be enforced: those limits; 0 for any other budget
    unsigned lost_kinds = 0;
    //! the rest of the call after its time limit was exceeded
    mutable QoreSandboxRest time_rest;
    //! the rest of the call after its memory limit was exceeded
    mutable QoreSandboxRest memory_rest;

    //! creates the static budget that marks a call whose limits (\a kinds) cannot be enforced
    DLLLOCAL QoreSandboxCallBudget(unsigned kinds);

    //! Returns the limits of the budget (QSB_LIMIT_*)
    DLLLOCAL unsigned getKinds() const {
        return lost_kinds ? lost_kinds : (limits.kinds() | (charge ? QSB_LIMIT_MEMORY : 0));
    }

    DLLLOCAL ~QoreSandboxCallBudget();
};

//! A list of referenced budgets, captured for a continuation of a call on another thread
typedef std::vector<QoreSandboxCallBudget*> QoreSandboxBudgetList;

//! Dereferences and removes all budgets in the list
DLLLOCAL void qore_sandbox_budgets_deref(QoreSandboxBudgetList& budgets);

//! The call budgets that apply to a thread, innermost last; only used by the thread itself
/** Each frame records the helper that attached it (the owner) and is removed by that helper.  See "What a call is"
    in design/sandbox-resource-limits.md.

    If a frame cannot be recorded (memory or the watchdog thread cannot be allocated), the call fails closed until the
    helper that failed leaves: \c SANDBOX-ERROR, naming the limits that cannot be enforced, is raised at every
    cancellation point and, if the call has a stack limit, at the next stack check.
*/
//! The isolation of the code that a trusted build entered by a sandboxed caller runs (qore#6536)
/** Code of a sandbox whose isolation domain (the tenant: QoreSandboxManager::setIsolationDomain()) differs from the
    caller's never runs there: the caller's sandboxes (\a callers) and the sandboxes of the Programs that created the
    builds from the caller's build to the innermost one (\a creators: the build's own code) may run, and sandboxes
    without a domain; see "Isolation domains" in design/sandbox-provenance.md.  Shared by the floors of nested builds
    and of continuations of the build's code (a thread, a pool task, async I/O: see QoreSandboxContext::isolation)
*/
class QoreSandboxIsolation : public QoreReferenceCounter {
public:
    //! Creates the isolation of a build that \a callers (referenced here; nullptr for a build that the outer build's
    //! own code entered) entered, inside the isolation \a outer (referenced here) of the outer build, or nullptr
    DLLLOCAL QoreSandboxIsolation(QoreSandboxManager* callers, QoreSandboxIsolation* outer);

    DLLLOCAL QoreSandboxIsolation(const QoreSandboxIsolation&) = delete;
    DLLLOCAL QoreSandboxIsolation& operator=(const QoreSandboxIsolation&) = delete;

    DLLLOCAL void ref() const {
        ROreference();
    }

    DLLLOCAL void deref() {
        if (ROdereference()) {
            delete this;
        }
    }

    //! Adds the sandbox of a Program that created a build (referenced here); may throw std::bad_alloc
    DLLLOCAL void addCreator(QoreSandboxManager* sm);

    //! Returns nullptr if the code of \a member (a plain manager) may run, else the domain that it has
    /** The code must be allowed by this build and by every outer build: a nested build never widens what may run
    */
    DLLLOCAL const std::string* refuses(const QoreSandboxManager* member) const;

    //! Returns the isolation domain of the innermost caller that has one, or nullptr
    DLLLOCAL const std::string* callerDomain() const;

    //! Returns the isolation of the outer build, or nullptr
    DLLLOCAL const QoreSandboxIsolation* getOuter() const {
        return outer;
    }

    //! Returns the isolation of the build that a continuation runs inline in (see join()), or nullptr
    DLLLOCAL const QoreSandboxIsolation* getJoined() const {
        return joined;
    }

    //! Returns the isolation of a continuation (\a captured) that runs inline inside a build (\a current): code must
    //! pass both; may throw std::bad_alloc
    DLLLOCAL static QoreSandboxIsolation* join(QoreSandboxIsolation* captured, QoreSandboxIsolation* current);

private:
    //! the sandboxes that governed the caller (referenced), or nullptr for a build that the outer build's own code
    //! entered
    QoreSandboxManager* callers;
    //! the isolation of the outer build (referenced), or nullptr
    QoreSandboxIsolation* outer;
    //! the isolation of the build that a continuation runs inline in (referenced; see join()), or nullptr
    QoreSandboxIsolation* joined = nullptr;

    //! Returns nullptr if this build allows the code of \a member, else its domain
    DLLLOCAL const std::string* levelRefuses(const QoreSandboxManager* member) const;
    //! the sandboxes of the Programs that created the builds (referenced)
    std::vector<QoreSandboxManager*> creators;

    DLLLOCAL ~QoreSandboxIsolation();
};

//! The number of threads with a refused entry (see QoreSandboxBudgetStack::isIsolationRefused()), so that the fast
//! paths that run code inline check the thread only while one exists
DLLLOCAL extern std::atomic<int> qore_sandbox_refused_threads;

//! The number of QoreSandboxIsolation objects that exist, so that the method call caches check the thread's isolation
//! only while one exists (see qore_sandbox_isolation_maybe_active(), qore#8466)
/** A thread runs with an isolation only while an object exists: one that it created, or that was handed to it with
    the continuation of a build (QoreSandboxContext::isolation), which was counted before the hand-over
*/
DLLLOCAL extern std::atomic<int> qore_sandbox_isolations;

class QoreSandboxBudgetStack {
public:
    DLLLOCAL QoreSandboxBudgetStack() = default;

    DLLLOCAL ~QoreSandboxBudgetStack();

    DLLLOCAL QoreSandboxBudgetStack(const QoreSandboxBudgetStack&) = delete;
    DLLLOCAL QoreSandboxBudgetStack& operator=(const QoreSandboxBudgetStack&) = delete;

    //! Returns true if no frame applies to the thread
    DLLLOCAL bool empty() const {
        // a continuation's floor in a build can have no frames (no sandbox with limits governs it): it is left too
        return frames.empty() && !lost_owner && !refused_owner && charge_floors.empty();
    }

    //! Returns true if the thread entered a sandbox whose code may not run in the trusted build that it runs
    /** Until the refused entry is left, nothing more is recorded, and the code must not run: every site that runs
        code after an entry raises \c SANDBOX-ISOLATION-ERROR (see raiseIsolation()), and so does every cancellation
        point (qore#6536)
    */
    DLLLOCAL bool isIsolationRefused() const {
        return refused_owner;
    }

    //! Raises \c SANDBOX-ISOLATION-ERROR for the refused entry (see isIsolationRefused())
    DLLLOCAL void raiseIsolation(ExceptionSink* xsink, const char* operation) const;

    //! Returns the isolation of the innermost trusted build of the thread, or nullptr (not referenced)
    DLLLOCAL QoreSandboxIsolation* currentIsolation() const {
        return charge_floors.empty() ? nullptr : charge_floors.back().iso;
    }

    //! Starts a new budget for \a sm and for each constituent of a composite manager that has a per-call limit (wall
    //! time, CPU time or stack) and no budget on this thread yet
    /** @param tid the current thread's TID
        @param sm the manager that governs the code the thread enters
        @param owner the helper that will call leave()
    */
    DLLLOCAL void enter(int tid, QoreSandboxManager* sm, const void* owner);

    //! Attaches budgets captured for a continuation of a call; an expired budget sets the limit bit at once
    /** @param in_build true if the budgets were captured in a trusted build: the continuation runs in a build with no
        caller (see suspendCharge()), until leave()
    */
    /** \a iso is the isolation of the build in which the continuation was captured; the isolation of a build that
        the thread runs holds as well (a continuation that runs on the thread of a build: a pool's cancel callback, a
        native callback; the workers that run tasks inherit no sandbox, so they have no floor; qore#6536)

        \a continued is true if the budgets are those of all calls of the code that started the continuation, not of
        one entry
    */
    DLLLOCAL void attach(int tid, const QoreSandboxBudgetList& budgets, const void* owner, bool in_build = false,
            QoreSandboxIsolation* iso = nullptr, bool continued = false);

    //! Returns the number of frames of the thread
    DLLLOCAL size_t frameCount() const {
        return frames.size();
    }

    //! Returns true if the thread runs a trusted build (see suspendCharge())
    DLLLOCAL bool inBuild() const {
        return !charge_floors.empty();
    }

    //! Enters the sandbox of the Program that created a trusted build capability, as the build's own code
    /** Its charge has the accounts of \a sm only: not the caller's, also when the caller is the code of that
        %Program (see enterInBuild())
    */
    DLLLOCAL void enterBuildOwn(int tid, QoreSandboxManager* sm, const void* owner);

    //! Removes the frames that \a owner attached, which must be on the top of the stack
    DLLLOCAL void leave(int tid, const void* owner) {
        if (!empty()) {
            leaveIntern(tid, owner);
        }
    }

    //! Adds a reference to each budget of the thread to \a out; may throw std::bad_alloc
    /** Inside a trusted build (see suspendCharge()), only the budgets entered in the build: a continuation of the
        build's own work is not a part of the caller's call
    */
    DLLLOCAL void capture(QoreSandboxBudgetList& out) const;

    //! Adds a reference to each budget of the frames that \a owner pushed to \a out (the budget that marks a call
    //! whose limits cannot be enforced if \a owner's call is one); may throw std::bad_alloc
    /** For budgets that are attached to the thread later, by entries that governed code makes in the call of
        \a owner (QoreProgramDeletionBudgetScope, qore#9751)
    */
    DLLLOCAL void captureOwner(const void* owner, QoreSandboxBudgetList& out) const;

    //! Gives each budget that \a owner started a number of its own (see QoreSandboxCallBudget::entry_id)
    /** For budgets that are started at once, but that different entries can attach; called before they are captured
    */
    DLLLOCAL void separateEntries(const void* owner);

    //! Adds a reference to each budget of the frames that \a owner pushed to \a out unless \a out already holds that
    //! budget or another budget of the same sandbox manager; may throw std::bad_alloc (qore#9788)
    DLLLOCAL void captureOwnerUnique(const void* owner, QoreSandboxBudgetList& out) const;

    //! Returns the first budget in \a in that belongs to \a own or \a creator (or to one of their constituents) and is
    //! over (QoreSandboxCallBudget::isOver(), qore#9751, qore#9788), or nullptr
    DLLLOCAL static QoreSandboxCallBudget* findOverFor(const QoreSandboxBudgetList& in, const QoreSandboxManager* own,
            const QoreSandboxManager* creator);

    //! Returns true if a budget in \a in that belongs to \a own or \a creator (or to one of their constituents) is over
    //! (QoreSandboxCallBudget::isOver(), qore#9751)
    DLLLOCAL static bool overFor(const QoreSandboxBudgetList& in, const QoreSandboxManager* own,
            const QoreSandboxManager* creator) {
        return findOverFor(in, own, creator) != nullptr;
    }

    //! Returns true if a budget of the thread's frames belongs to \a own or \a creator (or to one of their
    //! constituents), whether expired or not (qore#9788)
    DLLLOCAL bool hasActiveFor(const QoreSandboxManager* own, const QoreSandboxManager* creator) const;

    //! Returns true if \a budget is currently attached on the thread's frames (qore#9788)
    DLLLOCAL bool hasBudgetOnFrames(const QoreSandboxCallBudget* budget) const;

    //! Fast-path check: returns true if any budget on the thread's frames is over (expired or used up; qore#9788)
    DLLLOCAL bool hasAnyFramesOver() const {
        for (const Frame& frame : frames) {
            if (frame.budget->isOver()) {
                return true;
            }
        }
        return false;
    }

    //! Finds an expired or used-up budget belonging to \a own or \a creator on frames or \a del_scope (qore#9788)
    DLLLOCAL QoreSandboxCallBudget* findExpiredFor(const QoreSandboxManager* own, const QoreSandboxManager* creator,
            const QoreProgramDeletionBudgetScope* del_scope) const;

    //! Finds a budget for the cleanup of the sandbox of \a sm on the frames that is over, or returns nullptr
    /** For a thread that the cleanup started: it has that budget, but not the one that ended before (qore#9788)
    */
    DLLLOCAL QoreSandboxCallBudget* findCleanupOverFor(const QoreSandboxManager* sm) const;

    //! Returns true if the frames have a budget for the cleanup of \a own or \a creator that runs and is certain to end
    /** One with a limit for the whole call: a CPU-time limit for each period starts again with each period, and a limit
        that could not be recorded has no end.  checkPostExpiryFor() answers for one that is over
    */
    DLLLOCAL bool hasEndingCleanupFor(const QoreSandboxManager* own, const QoreSandboxManager* creator) const;

    //! Returns true if \a own or \a creator has such a budget, and the cleanup after each of their expired budgets ends
    /** One alone is not enough: the budget of the other sandbox can be much longer, and code whose own time has ended
        could create objects until then.  A combined sandbox has a budget for each of its members, and a sandbox can
        have several that have expired (see attachCleanupOrCheckRefuse())
    */
    DLLLOCAL bool hasEndingCleanupForAll(const QoreSandboxManager* own, const QoreSandboxManager* creator,
            const QoreProgramDeletionBudgetScope* del_scope) const;

    //! Attaches the one-time cleanup budget if an uncontrolled sandbox's first budget expired, or refuses if the
    //! cleanup budget is also over (or failed to allocate) and \a refuse_on_cleanup_over is true (qore#9788)
    /** With \a refuse_on_cleanup_over the innermost expired budget of each sandbox decides; otherwise (the destructor
        of an existing object) the cleanup budget of each expired budget is attached

        @return true if the operation was refused (SANDBOX-TIMEOUT raised in \a xsink)
    */
    DLLLOCAL bool attachCleanupOrCheckRefuse(int tid, const QoreSandboxManager* own,
            const QoreSandboxManager* creator, const void* owner, const QoreProgramDeletionBudgetScope* del_scope,
            ExceptionSink* xsink, bool refuse_on_cleanup_over, const char* operation);

    //! Checks whether a post-expiry operation (object construction/copy/deserialization or thread start) for
    //! \a own / \a creator is refused; if so raises SANDBOX-TIMEOUT in \a xsink and returns true (qore#9788)
    DLLLOCAL bool checkPostExpiryFor(const QoreSandboxManager* own, const QoreSandboxManager* creator,
            const QoreProgramDeletionBudgetScope* del_scope, ExceptionSink* xsink, const char* operation) const;

    //! Fail-closed post-expiry check when a non-builtin class's source Program cannot be loaded or referenced
    //! (qore#9788): refuses if any sandbox budget on the thread or \a del_scope is over
    DLLLOCAL bool checkPostExpiryAny(const QoreProgramDeletionBudgetScope* del_scope, ExceptionSink* xsink,
            const char* operation) const;

    //! Returns the first budget of the thread's frames that belongs to \a own or \a creator (or to one of their
    //! constituents) and has expired, or nullptr (qore#9751, qore#9788)
    DLLLOCAL QoreSandboxCallBudget* findFrameExpiredFor(const QoreSandboxManager* own,
            const QoreSandboxManager* creator) const;

    //! Returns true if a budget of the thread's frames that belongs to \a own or \a creator (or to one of their
    //! constituents) has expired: the budget of a call of the sandbox in which a deletion runs, for example (qore#9751)
    /** A budget that is used up without having expired does not count: the thread can continue a call that another
        thread runs in a deletion, and only that deletion ends with it (see overFor())
    */
    DLLLOCAL bool frameExpiredFor(const QoreSandboxManager* own, const QoreSandboxManager* creator) const {
        return findFrameExpiredFor(own, creator) != nullptr;
    }

    //! Records for the frames of \a owner that another budget of the same sandbox on the thread had expired already
    //! when they were attached (qore#9751)
    /** The code that runs under them then is stopped by the time that other code used up: it uses up nothing itself
        (see markUsedUp())
    */
    DLLLOCAL void noteExpiredBefore(const void* owner);

    //! Marks each budget in \a in that \a owner attached as used up if another budget of the same sandbox on the
    //! thread's frames expired while the code of \a owner ran under it (qore#9751)
    /** See QoreProgramDeletionBudgetScope::governedEnd()
    */
    DLLLOCAL void markUsedUp(const void* owner, const QoreSandboxBudgetList& in) const;

    //! Returns true if the current memory charge already includes \a sm's memory account (qore#9788)
    DLLLOCAL bool hasMemoryChargeFor(const QoreSandboxManager* sm) const;

    //! Adds a reference to each budget of \a in that \a own or \a creator (or one of their constituents) has to
    //! \a out, unless the thread has the budget already or \a out has one of its sandbox; may throw std::bad_alloc
    DLLLOCAL void selectFor(const QoreSandboxBudgetList& in, const QoreSandboxManager* own,
            const QoreSandboxManager* creator, QoreSandboxBudgetList& out) const;

    //! Starts the memory accounting of a trusted build (SandboxManager::createTrustedBuildCall())
    /** The memory that the build's own code allocates is shared state, charged to no call: the thread's charge is
        suspended.  Code that a sandbox governs and that the build runs is charged to the sandboxes that govern it, and
        also to the caller's call if a sandbox of the caller governs it (the caller's code), as when the caller calls
        it directly (see enter()).  Every call must be paired with resumeCharge(); may throw std::bad_alloc.

        @param callers the sandboxes that governed the caller when the build started (a manager or a composite), or
        nullptr; it must stay valid until resumeCharge()
    */
    DLLLOCAL void suspendCharge(const QoreSandboxManager* callers);

    //! Sets the isolation of the build that suspendCharge() started: its caller's, or that of the outer build for a
    //! build that the outer build's own code entered; \a own and \a creator are the sandboxes of the Program that
    //! created the build, or nullptr; may throw std::bad_alloc
    DLLLOCAL void setIsolation(QoreSandboxManager* callers, QoreSandboxManager* own, QoreSandboxManager* creator);

    //! Ends the memory accounting of a trusted build started with suspendCharge()
    DLLLOCAL void resumeCharge();

    //! Makes room for the floor of suspendLoader(), so that it cannot fail; may throw std::bad_alloc
    DLLLOCAL void reserveLoaderFloor() {
        charge_floors.reserve(charge_floors.size() + 1);
    }

    //! Keeps the thread's calls into sandboxes from the init closure of a module that their code loads (qore#10144)
    /** The closure runs above a floor, as a trusted build does (see suspendCharge()): its memory is charged to no call
        and the thread has the stack limit from before the calls, and what it starts on other threads captures no
        budget of the calls.  Code of a sandbox that has a budget below the floor is the loader's code: it runs under
        that budget again, with its charge and with the stack limit of the calls, also in a trusted build or in the
        init closure of another module that the closure runs.

        reserveLoaderFloor() must have been called at the same depth.  Every call must be paired with resumeLoader()
    */
    DLLLOCAL void suspendLoader() noexcept;

    //! Ends what suspendLoader() started
    DLLLOCAL void resumeLoader();

private:
    //! Enters \a sm inside a trusted build (see suspendCharge())
    DLLLOCAL void enterInBuild(int tid, QoreSandboxManager* sm, const void* owner, bool build_own = false);

    //! Returns true if \a sm is a sandbox that the build entered as its own (see enterBuildOwn())
    DLLLOCAL bool isBuildOwnSandbox(size_t floor_frames, const QoreSandboxManager* sm) const;

    //! Returns true if a call below a floor with \a floor_frames frames has a budget of one of \a count sandboxes
    DLLLOCAL bool hasFrameBelow(size_t floor_frames, QoreSandboxManager* const* managers, size_t count) const;

public:

    //! Returns the outermost expired budget, or nullptr if no budget of the thread has expired
    /** @param superseded if given, set to true if an expired budget was passed over, as the budget for the cleanup
        after it is on the stack and lasts: the limit stays exceeded for the code that called the cleanup
    */
    DLLLOCAL const QoreSandboxCallBudget* findExpired(bool* superseded = nullptr) const;

    //! Returns the budget that ends the code because of the given one, or nullptr if none does
    /** The budget itself if it has expired; the one for the cleanup after it if that is on the stack

        @param superseded set to true if the budget has expired, but the one for the cleanup after it lasts
    */
    DLLLOCAL QoreSandboxCallBudget* findEnding(QoreSandboxCallBudget* budget, bool& superseded) const;

    //! As findExpired(), for the cleanup of trusted code: leaves out the budgets whose cleanup time lasts
    /** Not those whose sandbox governs the code that cleans up (see qore_cleanup_is_governed())

        @param extra set to true if an expired budget was left out
    */
    DLLLOCAL const QoreSandboxCallBudget* findExpiredInCleanup(bool& extra) const;

    //! Returns the stack limit in bytes of the frame that set the given stack limit address, or 0 if none did
    /** Used to report which limit a thread exceeded (see check_stack())
    */
    DLLLOCAL int64 findStackLimit(size_t limit) const;

    //! Gets the thread's stack limit address before its calls into sandboxes tightened it (qore#10144)
    /** @return false if no call changed the limit; \a limit is not set then
    */
    DLLLOCAL bool getOuterStackLimit(size_t& limit) const;

    //! Gets the limit up to which the step of an exit block (see QoreExitBlockStackHelper) or the slice of a
    //! destructor (destructor_stack_floor) can go
    /** If the thread's own limit is in force, or an exit block runs on a destructor's slice of the guard, the step goes
        beyond it, but not beyond that of any entry into a sandbox.

        If a sandbox's limit is in force, the step goes beyond it only if it is the limit of the thread's innermost
        entry and the running code is that sandbox's or has none.  An entry has a frame for each sandbox that governs
        the Program, also the one that the call of the Program's method made (see joinEntry()): they are one entry here,
        whichever of their limits is in force.  The limits of all other entries hold, also that of an earlier call into
        the sandbox of the code that created the Program, and also in a thread that the code started; the thread's own
        does not, so a step that starts near it can use a part of the stack guard, less than without a sandbox.

        The slice of a destructor also goes beyond the limits of the innermost entry where the thread's own limit is in
        force: the end of the sandbox's stack can be a few bytes beyond it.
        Code of a sandbox that a trusted build or a module's init closure calls gets no step there: the innermost
        entry carries a charge, and does not say whose limit is in force.  The trusted code of the build has made no
        entry, and gets the step as its caller would.

        The limits of the code that loads a module do not count in the module's init closure, but in code of the
        loader's sandboxes that the closure calls, and in a trusted build that it runs.

        @param running the running Program or nullptr
        @param current the stack limit in force
        @param limit the limit with the whole step on input; tightened to those of the other entries
        @param destructor true for the slice of a destructor

        @return false if there is no step
    */
    DLLLOCAL bool getExitBlockStepLimit(QoreProgram* running, size_t current, size_t& limit,
            bool destructor = false) const;

    //! Notes that the frames just below those of \a owner were made by the call that \a owner enters the Program for
    /** A call of a method of a Program that the code of a sandbox created enters the sandbox of the object's creator
        before it enters the Program, which then has no frame of its own for that sandbox.  See getExitBlockStepLimit().

        @param owner the helper that entered the Program
        @param call the helper that entered the sandbox of the object's creator for this call
        @param own the Program's own sandbox or nullptr
        @param creator the sandbox of the code that created the Program or nullptr
    */
    DLLLOCAL void joinEntry(const void* owner, const void* call, const QoreSandboxManager* own,
        const QoreSandboxManager* creator);

    //! Returns true if a call of the thread into a sandbox has a stack size limit, applied or not
    /** In such a call, only a destructor that was called in it gets a slice of the stack beyond the limit
        (destructor_stack_floor, qore#6861); see getEntryDestructorDepth()
    */
    DLLLOCAL bool hasStackBudget() const;

    //! Returns the number of destructors that ran in the thread when its innermost call into a sandbox started
    DLLLOCAL unsigned getEntryDestructorDepth() const {
        return frames.empty() ? 0 : frames.back().destructor_depth;
    }

    //! Notes that the frames of \a owner were made for the destructor that is about to run
    /** The destructor of an object that the code of a sandbox created runs in that sandbox: it is counted already, but
        it is not one that called the code of the sandbox (see getEntryDestructorDepth())
    */
    DLLLOCAL void noteDestructorEntry(const void* owner);

    //! Tightens each limit to the tightest of that kind of the thread's calls into sandboxes (qore#9420)
    /** Each argument is a limit (0 = none) that is set to the limit of that kind of a budget of the thread if it is
        tighter: the limits that every call of the thread enforces, see qore_sandbox_limit_caps()
    */
    DLLLOCAL void tightenLimitCaps(QoreSandboxCallLimits& caps) const;

    //! Returns the innermost budget with a CPU-time limit, or nullptr if there is none
    DLLLOCAL QoreSandboxCallBudget* findCPUBudget() const;

    //! Returns true if the current call's limits cannot be enforced (see the class documentation)
    DLLLOCAL bool isLost() const {
        return lost_owner;
    }

    //! Returns true if the current call's stack limit cannot be enforced, so its stack was closed
    DLLLOCAL bool isStackLost() const {
        return lost_stack_closed;
    }

    //! Returns true if the current call has a stack limit that cannot be enforced, whether its stack could be closed
    //! or not (a call that starts past the thread's limit cannot close it)
    DLLLOCAL bool isStackLimitLost() const {
        return lost_owner && (lost_kinds & QSB_LIMIT_STACK);
    }

    //! Returns the rest of the call that charges \a account, which exceeds its limit, or nullptr if there is none
    /** The outermost call that charges the account: it includes the others
    */
    DLLLOCAL QoreSandboxRest* findMemoryRest(const QoreSandboxMemoryAccount* account) const;

    //! Returns true if the exceeded memory limits have been reported to the code of the calls that they belong to
    /** @param no_rest returned if none of the calls has a rest
    */
    DLLLOCAL bool memoryRestsReported(bool no_rest) const;

    //! Returns true if each of the exceeded time limits was reported, also if there is none
    /** @param cleanup as for findTimeRests()
    */
    DLLLOCAL bool timeRestsReported(bool cleanup) const;

    //! Starts the rests of the calls whose time has ended; a call has found the limits
    /** @param cleanup true in the cleanup of trusted code: leaves out the calls that findExpiredInCleanup() leaves out

        @return the monotonic time at which the first of the rests ends, or INT64_MAX if the time of no call has ended
    */
    DLLLOCAL int64 findTimeRests(bool cleanup) const;

    //! Starts the rests of the calls whose time has ended anew: the limits are reported
    DLLLOCAL void startTimeRests(bool cleanup) const;

    //! Takes a call of user code from the rest of each call whose time has ended
    /** Each of them must have calls left: a rest that is new gives no call that another one refuses.  The thread that
        runs a continuation can have a call of its own around it, whose time ends later than that of the continuation

        @return false if one of them has nothing left
    */
    DLLLOCAL bool takeTimeRestCall(bool cleanup) const;

    //! Returns the monotonic time at which the first of the rests of the exceeded memory limits ends
    /** @return INT64_MAX if none has started
    */
    DLLLOCAL int64 getMemoryRestDeadline() const;

    //! Starts the rests of the calls whose memory limits are exceeded; a call has found the limits
    DLLLOCAL void findMemoryRests() const;

    //! Starts the rests of the calls whose memory limits are exceeded anew: the limits are reported
    DLLLOCAL void startMemoryRests() const;

    //! Takes a call of user code from the rest of each call whose memory limit is exceeded
    /** Each of them must have calls left: a rest that is new gives no call that another one refuses

        @return false if one of them has nothing left, or if a limit is exceeded by more than cleanup code needs
    */
    DLLLOCAL bool takeMemoryRestCall() const;

    //! Clears the limit bit of the thread if none of its limits is exceeded, and forgets what was left after them
    /** A limit that is exceeded again is then like one that is exceeded first.  While the budget for the cleanup after
        a limit stands in for the expired one, the bit is cleared, but what is left of the calls is kept: the limit is
        pending again after the cleanup
    */
    DLLLOCAL void clearLimit(int tid) const;

    //! Ends the rests of the memory limits of the thread's calls that are not exceeded
    DLLLOCAL void resetMemoryRests() const;

    //! Sets the limit bit of the thread if it is charged again for memory whose limit is exceeded
    /** Code that ran under another charge has cleared the bit, as it does not see that limit; otherwise the limit
        would not be enforced until the next allocation that is charged.  Also for the thread that forked, in the child
        (qore_cancel_after_fork()).  A new call is not checked: the code of a sandbox that is over its limit can run to
        free memory until it needs more (qore#10483)
    */
    DLLLOCAL static void flagOverLimit();

private:
    //! Ends the rest of the memory limit of a call unless the limit is exceeded
    DLLLOCAL static void resetMemoryRest(const QoreSandboxCallBudget* budget);

    //! Calls \a f with the rest of each call whose time has ended, until it returns false
    template <typename F>
    DLLLOCAL void visitTimeRests(bool cleanup, F f) const;

    //! Calls \a f with the rest of each call whose memory limit is exceeded, until it returns false
    template <typename F>
    DLLLOCAL void visitMemoryRests(F f) const;

public:

    //! Raises the exception for a budget returned by findExpired(): \c SANDBOX-TIMEOUT, or \c SANDBOX-ERROR naming
    //! the limits that cannot be enforced
    DLLLOCAL void raise(const QoreSandboxCallBudget* budget, ExceptionSink* xsink, const char* operation) const;

    //! Raises \c SANDBOX-ERROR naming the limits of the call that cannot be enforced; the call must be lost
    DLLLOCAL void raiseLost(ExceptionSink* xsink, const char* operation) const;

    //! Raises \c STACK-LIMIT-EXCEEDED for the sandbox stack limit in bytes, with the limit in the exception argument
    DLLLOCAL static void raiseStackLimit(ExceptionSink* xsink, int64 bytes);

private:
    struct Frame {
        QoreSandboxCallBudget* budget;
        const void* owner;
        //! true for a frame of a budget below a trusted build that its code runs under again (see enterInBuild()); the
        //! budget is attached to the watchdog by its own frame
        bool shared;
        //! the thread's stack limit address before the frame was pushed
        size_t saved_stack_limit;
        //! the stack limit address the frame set, or 0 if it did not change the limit
        size_t applied_stack_limit;
        //! the address where the stack size limit of the frame's call ends, applied or not, or 0 if it has none
        size_t own_stack_limit;
        //! the thread's memory charge before the frame was pushed, if the frame set one
        QoreSandboxCharge* saved_charge;
        //! true if the frame made its budget's charge the thread's charge
        bool charge_set;
        //! true if another budget of the same sandbox had expired when the frame was attached (noteExpiredBefore())
        bool expired_before;
        //! the number of destructors that ran in the thread when the frame was pushed
        unsigned destructor_depth;
        //! true for a frame of a budget that was started before, in another entry or thread (see attach())
        bool attached = false;
        //! true for a frame of a continuation, whose budgets can be of several entries (see attach())
        bool continued = false;
        //! true for a frame of the entry that a destructor makes: \a destructor_depth does not count that destructor
        bool destructor = false;
    };
    std::vector<Frame> frames;
    //! Returns true if two frames that follow each other are of one entry into a sandbox
    DLLLOCAL static bool isSameEntry(const Frame& below, const Frame& above);
    //! Returns the index of the topmost frame at or above \a first that counts for stack-limit stepping, passing over
    //! Rule 3 cleanup frames (and their companion memory-only budgets) whose expired parent budget is on a frame in
    //! [first, top) (qore#9788)
    DLLLOCAL size_t findTopEffectiveFrame(size_t first) const;
    //! Returns the index of the first frame of the entry containing \a top, not below \a first
    /** @param first the first frame to look at; there must be one
        @param top the topmost effective frame returned by findTopEffectiveFrame(first)
    */
    DLLLOCAL size_t findInnermostEntry(size_t first, size_t top) const;
    //! Returns true if another budget of the sandbox of \a budget on the thread's frames has expired (qore#9751)
    DLLLOCAL bool otherExpired(const QoreSandboxCallBudget* budget) const;

    //! Returns true if \a b is an expired or used-up budget of \a own or \a creator that is not one for the cleanup
    DLLLOCAL static bool isExpiredFor(const QoreSandboxCallBudget* b, const QoreSandboxManager* own,
            const QoreSandboxManager* creator);

    //! Returns true if \a b is a budget for the cleanup that runs and is certain to end (see hasEndingCleanupFor())
    DLLLOCAL static bool isEndingCleanup(const QoreSandboxCallBudget* b);

    //! Returns true if the budget for the cleanup after \a b1, which has expired, is over or ends by itself here
    DLLLOCAL bool cleanupEnds(const QoreSandboxCallBudget* b1) const;

    //! The results of attachCleanup()
    enum class CleanupAttach { Done, Refused, Lost };

    //! Attaches the budget for the cleanup after \a b1, which has expired, if there is one (qore#9788)
    /** @param over set to the budget that refuses the operation with Refused, which is returned only with
        \a refuse_on_cleanup_over

        @return Lost if the budget could not be recorded: the call of \a owner is a lost one then
    */
    DLLLOCAL CleanupAttach attachCleanup(int tid, QoreSandboxCallBudget* b1, const void* owner,
            bool refuse_on_cleanup_over, QoreSandboxCallBudget*& over);
    //! a trusted build that the thread runs (see suspendCharge())
    struct BuildFloor {
        //! the number of frames when the build started
        size_t frames;
        //! the charge of the caller's call when the build started
        QoreSandboxCharge* saved;
        //! the sandboxes that governed the caller then, or nullptr
        const QoreSandboxManager* callers;
        //! the helper of a continuation that attached the floor (see attach()), or nullptr for a build
        const void* owner;
        //! the isolation of the code of the build (referenced), or nullptr if no sandboxed caller entered it
        QoreSandboxIsolation* iso = nullptr;
        //! true for the floor of a module's init closure (see suspendLoader())
        bool loader = false;
        //! with \a loader: the stack limit address of the calls below the floor, or 0 if it was not changed
        size_t loader_stack_limit = 0;
    };
    //! Returns the index of the first frame whose limits hold for what the running code does
    /** The init closure of a module is not a part of the calls into sandboxes below its floor (see suspendLoader())
    */
    DLLLOCAL size_t firstOwnFrame() const {
        return !charge_floors.empty() && charge_floors.back().loader ? charge_floors.back().frames : 0;
    }
    //! the trusted builds that the thread runs, innermost last
    std::vector<BuildFloor> charge_floors;
    //! the helper whose frame could not be recorded, or nullptr; see the class documentation
    const void* lost_owner = nullptr;
    //! the helper whose entry was refused for the isolation of the build, or nullptr; see isIsolationRefused()
    const void* refused_owner = nullptr;
    //! the isolation domain of the refused entry and that of the build's caller (for the exception)
    std::string refused_domain, refused_caller_domain;
    //! the stack limit before the refusal closed the stack (see refuseIsolation())
    size_t refused_saved_stack_limit = 0;
    //! true if the refusal closed the stack, so that the next stack check of any call fails
    bool refused_stack_closed = false;

    //! Refuses the entry of \a owner (see isIsolationRefused())
    DLLLOCAL void refuseIsolation(int tid, const void* owner, const std::string& domain,
            const std::string* caller_domain);

    //! Refuses the entry of \a owner and returns true if the isolation of the innermost build refuses \a sm
    DLLLOCAL bool checkIsolation(int tid, QoreSandboxManager* sm, const void* owner);

public:
    //! Returns the isolation domain that the innermost build refuses for \a sm, or nullptr if it may run there
    DLLLOCAL const std::string* isolationRefuses(const QoreSandboxManager* sm) const;

private:
    //! the kinds of the limits of the lost call (QSB_LIMIT_*)
    unsigned lost_kinds = 0;
    //! the limits of the lost call; 0 for one that is not known (a continuation of a lost call)
    QoreSandboxCallLimits lost_limits;
    //! the thread's stack limit address before a lost call with a stack limit closed it, see lose()
    size_t lost_saved_stack_limit = 0;
    //! true if lose() closed the thread's stack
    bool lost_stack_closed = false;

    DLLLOCAL bool hasBudgetFor(const QoreSandboxManager* sm) const;
    //! Starts what a call into \a sm (a plain manager) needs: its budget, if it has none on the thread yet, or only a
    //! charge of its memory, if it has a memory limit that the thread's charge does not count for yet
    DLLLOCAL void enterSandbox(int tid, QoreSandboxManager* sm, const void* owner);
    //! Starts a budget for a call into \a sm (a plain manager) if a limit is set in \a limits
    DLLLOCAL void startBudget(int tid, QoreSandboxManager* sm, const QoreSandboxCallLimits& limits,
            const void* owner);
    //! Starts a budget for a call into \a sm (a plain manager) with a memory limit only
    DLLLOCAL void startMemoryBudget(int tid, QoreSandboxManager* sm, int64 memory_bytes, const void* owner);
    //! Pushes a frame for a referenced budget and applies its stack limit; may throw std::bad_alloc (nothing changed)
    DLLLOCAL void pushFrame(QoreSandboxCallBudget* budget, const void* owner);
    //! Pops the top frame and restores the stack limit; returns its budget (the reference passes to the caller)
    DLLLOCAL QoreSandboxCallBudget* popFrame();
    //! Fails the call closed: \a kinds are the limits that cannot be enforced, the values 0 if they are not known
    DLLLOCAL void lose(int tid, const void* owner, unsigned kinds, const QoreSandboxCallLimits& limits);

    //! Fails the call of a budget closed
    DLLLOCAL void lose(int tid, const void* owner, const QoreSandboxCallBudget* budget);
    DLLLOCAL void leaveIntern(int tid, const void* owner);
};

//! Notes that no time or memory limit of the current thread is exceeded any more (ThreadData::noteNoLimitPending())
DLLLOCAL void qore_note_no_limit_pending();

#ifdef DEBUG
//! Makes the next \a count budget recordings fail as if no memory could be allocated (debug builds, for tests)
DLLLOCAL void qore_sandbox_dbg_fail_next_budgets(int count);
//! Makes the next lookups of the sandboxes that govern a call after an interrupt fail as without memory
DLLLOCAL void qore_sandbox_dbg_fail_next_lookups(int count);
//! Throws std::bad_alloc if qore_sandbox_dbg_fail_next_lookups() asked for it
DLLLOCAL void qore_sandbox_dbg_check_lookup();
//! Makes the next count calls that this thread takes from a rest find that another thread has just ended the rest
/** A rest of a time or memory limit is reset, and an interrupt is cleared, after the call has found the limit
*/
DLLLOCAL void qore_sandbox_dbg_end_next_rests(int count);
//! Returns true if qore_sandbox_dbg_end_next_rests() asked for it
DLLLOCAL bool qore_sandbox_dbg_ends_rest();

//! Returns the CPU time in nanoseconds that the threads of a budget have used, as the watchdog measures it
DLLLOCAL int64 qore_sandbox_dbg_measure_cpu(const QoreSandboxCallBudget* budget);

//! Returns the CPU time used by the current thread's innermost call with a CPU-time limit, or -1 if there is none
/** Defined in thread.cpp (debug builds, for tests)
*/
DLLLOCAL int64 qore_sandbox_dbg_cpu_used();

//! Moves the start of the present CPU period of a budget back by \a ms, as if the watchdog looked so much later
DLLLOCAL void qore_sandbox_dbg_age_cpu_period(QoreSandboxCallBudget* budget, int64 ms);

//! Moves the present CPU period of the current thread's innermost call with a CPU-time limit back by \a ms
/** Defined in thread.cpp (debug builds, for tests)

    @return true if there is such a call
*/
DLLLOCAL bool qore_sandbox_dbg_age_cpu_period(int64 ms);

//! Lets the present CPU period of a budget end in \a ms; the time of the watchdog's next look does not change
DLLLOCAL void qore_sandbox_dbg_end_cpu_period_in(QoreSandboxCallBudget* budget, int64 ms);

//! Lets the present CPU period of the current thread's innermost call with a CPU-time limit end in \a ms
/** Defined in thread.cpp (debug builds, for tests)

    @return true if there is such a call
*/
DLLLOCAL bool qore_sandbox_dbg_end_cpu_period_in(int64 ms);

//! Returns true if a call has used up its CPU time for each period, for the given values of a look
/** @param limit_ms the limit
    @param period_ms the length of a period
    @param threads the most threads that ran the call at once
    @param used_us the CPU time used since the period started
    @param elapsed_us the time since the period started, more than \a period_ms for a late look
*/
DLLLOCAL bool qore_sandbox_dbg_cpu_period_used_up(int64 limit_ms, int64 period_ms, int64 threads, int64 used_us,
    int64 elapsed_us);

//! Returns the time in microseconds until the next look at a call with a limit for each period, for the given values
/** @param limit_ms the limit
    @param period_ms the length of a period
    @param threads the number of threads that run the call
    @param used_us the CPU time used since the period started
    @param elapsed_us the time since the period started
    @param idle true if the call waited since the last look
*/
DLLLOCAL int64 qore_sandbox_dbg_cpu_next_look(int64 limit_ms, int64 period_ms, int64 threads, int64 used_us,
    int64 elapsed_us, bool idle);

//! Returns the number of times that the watchdog has looked at the CPU time of a call (debug builds, for tests)
DLLLOCAL int64 qore_sandbox_dbg_cpu_looks();

//! Returns the number of call budget frames of the current thread (debug builds, for tests)
DLLLOCAL int64 qore_sandbox_dbg_budget_frames();
#endif

//! Tightens the current thread's stack limit to \a bytes from the current stack position if that is tighter
/** Defined in thread.cpp, which owns the thread's stack guard (check_stack())

    @param saved set to the thread's previous stack limit address
    @param end if not nullptr, set to the address where the \a bytes end, also if the limit was not changed
    @return the new stack limit address, or 0 if the limit was not changed
*/
DLLLOCAL size_t qore_sandbox_tighten_stack(int64 bytes, size_t& saved, size_t* end = nullptr);

//! Tightens the current thread's stack limit to the address \a limit if that is tighter
/** Defined in thread.cpp; @see qore_sandbox_tighten_stack() for the arguments and the return value
*/
DLLLOCAL size_t qore_sandbox_tighten_stack_to(size_t limit, size_t& saved);

//! Sets the current thread's stack limit address and returns the previous one; defined in thread.cpp
DLLLOCAL size_t qore_sandbox_swap_stack(size_t limit);

//! Restores the current thread's stack limit address saved by qore_sandbox_tighten_stack()
DLLLOCAL void qore_sandbox_restore_stack(size_t saved);

//! Restores the current thread's stack limit address as a frame ends
/** If the frame tightened the limit and was there when the floor of a destructor was set (see
    @ref destructor_stack_floor), the limit that the floor replaced ends with it, and so does the floor: the
    destructor's code has returned, or a part of it has.  The floor stays when a frame ends that did not tighten the
    limit, or that is newer than the floor.

    @param applied the address that the frame set, or 0 if it did not change the limit
    @param saved the address from before the frame
    @param frame_count the number of the thread's frames with this one
*/
DLLLOCAL void qore_sandbox_leave_stack(size_t applied, size_t saved, size_t frame_count);

//! Stops the watchdog thread (see QoreWatchdog); called by qore_cleanup()
DLLLOCAL void qore_sandbox_watchdog_stop();

//! Starts the watchdog thread again in a child created with fork() if timed events (calls with a deadline,
//! cancellation scopes with a deadline) are pending
DLLLOCAL void qore_sandbox_watchdog_after_fork();

#endif
