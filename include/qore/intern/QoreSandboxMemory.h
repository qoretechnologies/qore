/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSandboxMemory.h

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

// Sandbox memory accounting: see "Phase 4: memory" in design/sandbox-resource-limits.md

#ifndef _QORE_INTERN_QORESANDBOXMEMORY_H
#define _QORE_INTERN_QORESANDBOXMEMORY_H

#include <qore/QoreSandboxManager.h>

#include "qore/intern/QoreInlineMacros.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

class BinaryNode;
class ExceptionSink;
class QoreSandboxContext;
class QoreSandboxManager;
class QoreValue;
class StreamBase;

//! What a sandbox can have waiting in the queues of the async I/O controller; see QoreAsyncQueueSlot
enum QoreAsyncQueueKind : unsigned {
    //! a task submitted with AsyncIoController::submitTask()
    QAQK_TASK = 0,
    //! a timer
    QAQK_TIMER = 1,
};

//! The most waiting tasks or timers of a sandbox by default
constexpr uint32_t QORE_ASYNC_QUEUE_LIMIT_DEFAULT = 10000;

class QoreSandboxCallBudget;

struct QoreSandboxInterruptRests;

//! Numbers of refused accesses by kind, which only grow; see qore_raise_access_refusal() (qore#10461)
class QoreAccessRefusalCounts {
public:
    //! the number of kinds (see QoreAccessKind)
    static constexpr size_t Kinds = 4;

    DLLLOCAL void add(QoreAccessKind kind) {
        assert(static_cast<size_t>(kind) < Kinds);
        counts[static_cast<size_t>(kind)].fetch_add(1, std::memory_order_relaxed);
    }

    DLLLOCAL int64_t get(QoreAccessKind kind) const {
        assert(static_cast<size_t>(kind) < Kinds);
        return counts[static_cast<size_t>(kind)].load(std::memory_order_relaxed);
    }

private:
    std::atomic<int64_t> counts[Kinds] = {};
};

//! The memory in bytes that the cleanups of trusted code may use in a call that exceeds a memory limit, beyond what the
//! call uses when the first of them runs (see QORE_SANDBOX_CLEANUP_TIME_US)
constexpr int64_t QORE_SANDBOX_CLEANUP_BYTES = 1024 * 1024;

//! The memory used by the data of one sandbox: one per QoreSandboxManager
/** Referenced by its manager and by every charge that charges it, so it outlives the manager while data charged to
    it is alive.  \c used includes the bytes that threads have borrowed and not used yet (see QoreSandboxMemTls).
*/
class QoreSandboxMemoryAccount {
public:
    DLLLOCAL QoreSandboxMemoryAccount() = default;

    DLLLOCAL QoreSandboxMemoryAccount(const QoreSandboxMemoryAccount&) = delete;
    DLLLOCAL QoreSandboxMemoryAccount& operator=(const QoreSandboxMemoryAccount&) = delete;

    DLLLOCAL void ref() {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    DLLLOCAL void deref() {
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete this;
        }
    }

    //! Counts one waiting task or timer more, if the limit allows it; returns false if not
    DLLLOCAL bool takeAsyncQueueSlot(QoreAsyncQueueKind kind, unsigned generation);

    //! Counts one waiting task or timer less; does nothing in a child process of the one that counted it
    DLLLOCAL void giveAsyncQueueSlot(QoreAsyncQueueKind kind, unsigned generation);

    //! Returns the number of waiting tasks or timers
    DLLLOCAL uint32_t getAsyncQueueCount(QoreAsyncQueueKind kind) const;

    //! Returns the limit for waiting tasks or timers from a value of \a async_limits; 0 = none
    DLLLOCAL static uint32_t asyncQueueLimit(uint64_t limits, QoreAsyncQueueKind kind) {
        return static_cast<uint32_t>(kind == QAQK_TASK ? limits >> 32 : limits);
    }

    //! Returns the value of \a async_limits for the two limits
    DLLLOCAL static constexpr uint64_t asyncQueueLimits(uint32_t max_tasks, uint32_t max_timers) {
        return (static_cast<uint64_t>(max_tasks) << 32) | max_timers;
    }

    //! Returns true if the account has a limit and its use exceeds it
    DLLLOCAL bool isOverLimit() const {
        int64_t l = limit.load(std::memory_order_relaxed);
        return l > 0 && used.load(std::memory_order_relaxed) > l;
    }

    //! Returns true if the threads charged to the account have not been told that its limit is exceeded; notes it
    DLLLOCAL bool takePassOn() {
        return !passed_on.load(std::memory_order_relaxed) && !passed_on.exchange(true, std::memory_order_relaxed);
    }

    //! The limit is not exceeded any more: the next time is passed on again
    DLLLOCAL void resetPassOn() {
        if (passed_on.load(std::memory_order_relaxed)) {
            passed_on.store(false, std::memory_order_relaxed);
        }
    }

    //! Returns true if the use exceeds the limit by more than cleanup code needs: an eighth, or 1 MB if that is more
    DLLLOCAL bool isFarOverLimit() const {
        int64_t l = limit.load(std::memory_order_relaxed);
        return l > 0 && used.load(std::memory_order_relaxed) - l > std::max<int64_t>(l / 8, 1024 * 1024);
    }

    //! Returns the bit of the account in the masks of the accounts that threads are charged to; accounts can share one
    DLLLOCAL uint64_t getMask() const {
        return mask;
    }

    //! the bytes charged to the account
    std::atomic<int64_t> used{0};
    //! the limit in bytes, 0 for none
    std::atomic<int64_t> limit{0};
    //! how many times \c SANDBOX-MEMORY-LIMIT was raised for this account; it only grows
    std::atomic<int64_t> refusals{0};
    //! how many accesses were refused to code that the sandbox governs (qore#10461)
    QoreAccessRefusalCounts access_refusals;

    //! the most time zones that code governed by the sandbox may load from paths (qore#7566); 0 = none (default)
    /** Set only by code that is not restricted (see qore_sandbox_set_tz_path_limits()); zones are never freed, so the
        zones and bytes charged below stay charged for the life of the account
    */
    std::atomic<int64_t> tz_max_zones{0};
    //! the most memory in bytes that the time zones loaded from paths may use (qore#7566); 0 = none (default)
    std::atomic<int64_t> tz_max_bytes{0};
    //! the time zone name entries charged to the account (qore#7566)
    std::atomic<int64_t> tz_zones{0};
    //! the time zone memory in bytes charged to the account (qore#7566)
    std::atomic<int64_t> tz_bytes{0};

    //! the CPU time limit for each period of a call (qore#10150): the limit in milliseconds in the upper 32 bits and
    //! the length of the periods in milliseconds in the lower ones; 0 = none (default)
    /** One value, so that a call never starts with a part of a change
    */
    std::atomic<uint64_t> cpu_period{0};
    //! the running calls into the sandbox whose CPU time is measured, and their number; guarded by the watchdog lock
    /** Each is referenced by its threads and removes itself when its last reference goes; see
        qore_sandbox_get_call_cpu_times()
    */
    QoreSandboxCallBudget* cpu_calls = nullptr;
    size_t cpu_call_count = 0;

    //! the most waiting tasks (upper half) and timers (lower half), 0 for none (see qore_sandbox_set_async_queue_limits())
    /** In one word, so that they are compared and set together without a lock
    */
    std::atomic<uint64_t> async_limits{asyncQueueLimits(QORE_ASYNC_QUEUE_LIMIT_DEFAULT,
        QORE_ASYNC_QUEUE_LIMIT_DEFAULT)};
    //! the accounts of the sandboxes that governed the creation of this one and their creators', with references
    /** Set before the manager of the account can be used by other code, never changed.  What waits for a sandbox counts
        in the sandboxes that created it as well, also when the host calls the code of the inner one directly
    */
    std::vector<QoreSandboxMemoryAccount*> creators;

    //! what the threads that have found an interrupt requested of the sandbox have left, or nullptr before the first
    /** Kept here as a module can create a QoreSandboxManager, whose size is therefore part of the module API.  The
        manager deletes it; guarded by the lock of the rests in QoreSandboxManager.cpp
    */
    QoreSandboxInterruptRests* interrupt_rests = nullptr;
    //! the serial of the last interrupt requested of the sandbox, for the threads that started after it (see
    //! qore_sandbox_manager_ops::startInterruptRest())
    std::atomic<uint64_t> interrupt_serial{0};

private:
    //! see takePassOn()
    std::atomic<bool> passed_on{false};

    //! Returns the bit of a new account
    DLLLOCAL static uint64_t nextMask();

    std::atomic<int> refs{1};
    //! the number of waiting tasks and timers (lower half), with the fork generation that counted them (upper half)
    /** A child process has none of the tasks and timers of its parent: a count of another generation is 0
    */
    std::atomic<uint64_t> async_counts[2]{};

    DLLLOCAL ~QoreSandboxMemoryAccount();

    //! see getMask()
    const uint64_t mask = nextMask();
};

//! A list of accounts with a reference to each
class QoreSandboxAccountList {
public:
    DLLLOCAL QoreSandboxAccountList() = default;
    DLLLOCAL QoreSandboxAccountList(QoreSandboxAccountList&& old) noexcept : accounts(std::move(old.accounts)) {
        old.accounts.clear();
    }
    DLLLOCAL QoreSandboxAccountList(const QoreSandboxAccountList&) = delete;
    DLLLOCAL QoreSandboxAccountList& operator=(const QoreSandboxAccountList&) = delete;

    DLLLOCAL ~QoreSandboxAccountList() {
        for (QoreSandboxMemoryAccount* account : accounts) {
            account->deref();
        }
    }

    //! Adds the account of the sandbox, or of each member of a composition, and those of their creators, each once
    /** May throw std::bad_alloc, with the accounts added so far in the list
    */
    DLLLOCAL void add(const QoreSandboxManager* sm);

    //! Returns true if both lists have the same accounts
    DLLLOCAL bool operator==(const QoreSandboxAccountList& other) const;

    std::vector<QoreSandboxMemoryAccount*> accounts;

private:
    DLLLOCAL void add(QoreSandboxMemoryAccount* account);
};

//! The place of a waiting task or timer of sandboxed code in the queues of the async I/O controller
/** Counts in the account of each sandbox of the code and of their creators.  It is made before anything is queued,
    goes with the entry, and gives its counts back when it is destroyed, on whatever thread and way the entry ends.
    The first account that has reached its limit refuses it.

    Work of the host has none: a null pointer.
*/
class QoreAsyncQueueSlot {
public:
    //! Returns a slot for work of the sandbox, or nullptr if there is no sandbox or \a xsink has an exception
    /** @param ctx the context of the work: it counts in the sandbox that governs it and in those of the calls that it
        was started in (QoreSandboxContext::enclosing), as a thread does
        @param kind what is to wait
        @param method the name of the calling method for the exception
        @param reuse if given and it has a slot of the same accounts, this one is taken over, which cannot be refused
        @param xsink \c SANDBOX-QUEUE-LIMIT is raised here

        May throw std::bad_alloc
    */
    DLLLOCAL static std::unique_ptr<QoreAsyncQueueSlot> take(const QoreSandboxContext& ctx, QoreAsyncQueueKind kind,
            const char* method, std::unique_ptr<QoreAsyncQueueSlot>* reuse, ExceptionSink* xsink);

    DLLLOCAL ~QoreAsyncQueueSlot();

    DLLLOCAL QoreAsyncQueueSlot(const QoreAsyncQueueSlot&) = delete;
    DLLLOCAL QoreAsyncQueueSlot& operator=(const QoreAsyncQueueSlot&) = delete;

private:
    DLLLOCAL QoreAsyncQueueSlot(QoreSandboxAccountList&& accounts, QoreAsyncQueueKind kind);

    const QoreSandboxAccountList list;
    const QoreAsyncQueueKind kind;
    const unsigned generation;
    //! the number of accounts at the start of the list that count the slot
    size_t counted = 0;
};

using QoreAsyncQueueSlotPtr = std::unique_ptr<QoreAsyncQueueSlot>;

//! The queue limits of a sandbox and what waits for it
struct QoreAsyncQueueInfo {
    int64_t max_tasks = 0;
    int64_t max_timers = 0;
    int64_t tasks = 0;
    int64_t timers = 0;
};

//! Returns the queue limits and counts; for a composition the strictest limits and the highest counts of its members
DLLLOCAL QoreAsyncQueueInfo qore_sandbox_get_async_queue_info(const QoreSandboxManager* sm);

//! Sets the queue limits (0 = none); code that is untrusted, or acts for such code, can only make them stricter
/** @return 0 for success, -1 if an exception was raised
*/
DLLLOCAL int qore_sandbox_set_async_queue_limits(QoreSandboxManager* sm, int64_t max_tasks, int64_t max_timers,
        ExceptionSink* xsink);

//! What the memory of the storage created in one call is charged to: the accounts of the call's sandbox and of every
//! enclosing sandbox call with a memory limit
/** Storage (the buffer of a string, list or binary, the members of a hash) records the charge it was charged to and
    releases its bytes to it when it shrinks or is freed, on whatever thread.  The charge lives while its one hold
    lasts, that of the call (QoreSandboxCallBudget, which a captured continuation shares), or while any bytes are
    charged to it: both are kept in one atomic word, and whoever takes it to zero deletes the charge.  No references
    are counted here: everything else that needs the charge, such as a container, has bytes charged to it.
*/
class QoreSandboxCharge {
public:
    //! the hold of the call in the state word; the bytes are below it
    static constexpr uint64_t HOLD = 1ull << 44;

    //! Creates a charge with its one hold; takes over the references of the accounts (innermost first)
    DLLLOCAL QoreSandboxCharge(std::vector<QoreSandboxMemoryAccount*>&& accounts)
            : accounts(std::move(accounts)) {
        for (const QoreSandboxMemoryAccount* account : this->accounts) {
            mask |= account->getMask();
        }
    }

    DLLLOCAL QoreSandboxCharge(const QoreSandboxCharge&) = delete;
    DLLLOCAL QoreSandboxCharge& operator=(const QoreSandboxCharge&) = delete;

    //! Gives up the hold that the charge was created with; the charge must not be used afterwards
    /** There is no way to take another one: whatever else keeps the charge has bytes charged to it
    */
    DLLLOCAL void unhold() {
        if (state.fetch_sub(HOLD, std::memory_order_acq_rel) == HOLD) {
            delete this;
        }
    }

    //! Charges bytes to every account; returns the innermost account over its limit, or nullptr
    DLLLOCAL QoreSandboxMemoryAccount* add(int64_t n);

    //! Releases bytes from every account; can delete the charge, which must not be used afterwards
    DLLLOCAL void sub(int64_t n);

    //! Returns the innermost account over its limit, or nullptr
    DLLLOCAL QoreSandboxMemoryAccount* findOverLimit() const;

    //! Returns true if the cleanup of trusted code may use \a n more bytes although a limit is exceeded
    /** The first call after the limit was exceeded sets what the call's cleanups may use, live data only; a call before
        that, for an allocation that would exceed it, sets nothing
    */
    DLLLOCAL bool cleanupAllows(int64_t n);

    //! Returns true if a limit is exceeded that the other threads charged to it have not been told of; notes it
    /** For code that goes on after the limit: once for each account and each time that its limit is exceeded
    */
    DLLLOCAL bool takePassOn();

    //! Ends what cleanupAllows() and takePassOn() started: no limit is exceeded any more
    DLLLOCAL void endCleanup() {
        if (cleanup_limit.load(std::memory_order_relaxed)) {
            cleanup_limit.store(0, std::memory_order_relaxed);
        }
        for (QoreSandboxMemoryAccount* account : accounts) {
            account->resetPassOn();
        }
    }

    //! Returns the smallest number of bytes that any account with a limit has left (INT64_MAX if none has a limit)
    DLLLOCAL int64_t remaining() const;

    //! Returns the bits of the accounts charged (see QoreSandboxMemoryAccount::getMask())
    DLLLOCAL uint64_t getMask() const {
        return mask;
    }

    //! the accounts charged, referenced, innermost first
    const std::vector<QoreSandboxMemoryAccount*> accounts;

private:
    //! see getMask()
    uint64_t mask = 0;
    //! the hold of the call (HOLD) and the charged bytes
    std::atomic<uint64_t> state{HOLD};
    //! the most bytes that can be charged while cleanups of trusted code run over a limit, 0 if none has run
    std::atomic<int64_t> cleanup_limit{0};

    DLLLOCAL ~QoreSandboxCharge();
};

//! The current thread's charge and the bytes it has borrowed from it
/** Charging and releasing against the current charge only adjusts the thread's balance; the thread goes to the
    charge's atomic counters only to borrow more or to return what it does not need.  Code outside a sandbox call with
    a memory limit has no charge and pays one thread-local load and a null check.
*/
struct QoreSandboxMemTls {
    //! the charge of the innermost sandbox call with a memory limit, or nullptr
    QoreSandboxCharge* charge;
    //! the bytes borrowed from charge that the thread has not used yet
    int64_t balance;
};

//! the current thread's charge (see QoreSandboxMemTls)
DLLLOCAL extern thread_local constinit QoreSandboxMemTls qore_sb_mem;

//! the most a thread keeps borrowed after releasing memory; it returns the rest
constexpr int64_t QORE_SB_MAX_BALANCE = 512 * 1024;

//! Charges bytes to a charge: a refill from the charge when it is the thread's own, else a direct charge
DLLLOCAL void qore_sb_charge_slow(QoreSandboxCharge* charge, int64_t n);

//! Releases bytes to a charge that is not the thread's own or when the thread's balance is full
DLLLOCAL void qore_sb_release_slow(QoreSandboxCharge* charge, int64_t n);

//! Charges bytes to the given charge
static inline void qore_sb_charge(QoreSandboxCharge* charge, size_t n) {
    QoreSandboxMemTls& t = qore_sb_mem;
    if (charge == t.charge && t.balance >= static_cast<int64_t>(n)) {
        t.balance -= static_cast<int64_t>(n);
        return;
    }
    qore_sb_charge_slow(charge, static_cast<int64_t>(n));
}

//! Releases bytes to the given charge; the charge can be deleted if it is not the thread's own
static inline void qore_sb_release(QoreSandboxCharge* charge, size_t n) {
    QoreSandboxMemTls& t = qore_sb_mem;
    if (charge == t.charge && t.balance + static_cast<int64_t>(n) <= QORE_SB_MAX_BALANCE) {
        t.balance += static_cast<int64_t>(n);
        return;
    }
    qore_sb_release_slow(charge, static_cast<int64_t>(n));
}

//! Accounts a change in the size of storage
/** @param owner the charge that the storage records; set to the thread's charge when storage without one grows in a
    sandbox call with a memory limit, which then pays for all of it
    @param old_size the size that is charged to \a owner (if set) before the change
    @param new_size the size after the change; at 0 the owner is cleared, since storage with no bytes does not keep a
    charge alive
*/
static inline void qore_sb_resize(QoreSandboxCharge*& owner, size_t old_size, size_t new_size) {
    if (!owner) {
        if (new_size <= old_size) {
            return;
        }
        QoreSandboxCharge* current = qore_sb_mem.charge;
        if (!current) {
            return;
        }
        owner = current;
        qore_sb_charge(current, new_size);
        return;
    }
    if (new_size > old_size) {
        qore_sb_charge(owner, new_size - old_size);
    } else if (!new_size) {
        // storage with no bytes does not keep the charge alive, so it does not record it
        QoreSandboxCharge* charge = owner;
        owner = nullptr;
        qore_sb_release(charge, old_size);
    } else if (new_size < old_size) {
        qore_sb_release(owner, old_size - new_size);
    }
}

//! Accounts storage that is freed or that leaves accounting (its size is released and the owner cleared)
static inline void qore_sb_free(QoreSandboxCharge*& owner, size_t size) {
    if (owner) {
        QoreSandboxCharge* charge = owner;
        owner = nullptr;
        qore_sb_release(charge, size);
    }
}

//! What a piece of storage has charged: the charge and the bytes charged to it
/** The storage calls sync() with its size whenever the size changes and release() when it is freed or its buffer
    leaves it.  Releases always use the recorded number of bytes, so the accounts stay balanced even if a change in
    size is not synced.
*/
struct QoreSandboxChargeRecord {
    //! the charge, or nullptr if nothing is charged
    QoreSandboxCharge* charge = nullptr;
    //! the bytes charged to it
    size_t charged = 0;

    //! Accounts the storage's current size
    /** Storage without a charge that is not empty is charged to the current thread's call, if it has a memory limit;
        storage with a charge charges the difference to it (whichever thread changes it).  Empty storage does not
        keep a charge.

        The test for storage that is not charged on a thread without a memory limit, the common case, is inlined
        explicitly: GCC's decision to inline the function into the growth of a list depended on the size of the
        libqore unit (qore#8024)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void sync(size_t size) {
        if (!charge && (!size || !qore_sb_mem.charge)) {
            return;
        }
        syncCharged(size);
    }

    //! sync() of storage that has a charge or is to get one
    DLLLOCAL QORE_INTERN_NOINLINE void syncCharged(size_t size) {
        if (!charge) {
            QoreSandboxCharge* current = qore_sb_mem.charge;
            assert(size && current);
            charge = current;
            charged = size;
            qore_sb_charge(current, size);
            return;
        }
        if (size == charged) {
            return;
        }
        if (!size) {
            release();
            return;
        }
        if (size > charged) {
            qore_sb_charge(charge, size - charged);
        } else {
            qore_sb_release(charge, charged - size);
        }
        charged = size;
    }

    //! Charges storage that has no charge to the given one, whichever call the current thread runs
    DLLLOCAL void adopt(QoreSandboxCharge* c, size_t size) {
        if (!charge && size) {
            charge = c;
            charged = size;
            qore_sb_charge(c, size);
        }
    }

    //! Releases what is charged
    DLLLOCAL void release() {
        if (charge) {
            QoreSandboxCharge* c = charge;
            size_t n = charged;
            charge = nullptr;
            charged = 0;
            qore_sb_release(c, n);
        }
    }

    //! Swaps with the record of storage whose buffer is swapped with this one's
    DLLLOCAL void swap(QoreSandboxChargeRecord& other) {
        std::swap(charge, other.charge);
        std::swap(charged, other.charged);
    }
};

//! Makes \a charge the current thread's charge; returns the previous one, whose borrowed bytes are returned to it
DLLLOCAL QoreSandboxCharge* qore_sb_set_charge(QoreSandboxCharge* charge);

//! Returns the innermost account of the current thread's charge that is over its limit, or nullptr
/** Returns the thread's borrowed bytes first, so that they do not count against the limit
*/
DLLLOCAL QoreSandboxMemoryAccount* qore_sb_find_over_limit();

//! Marks the current thread as over a memory limit: its next cancellation point raises \c SANDBOX-MEMORY-LIMIT
DLLLOCAL void qore_sb_flag_over_limit();

//! Makes the other threads that are charged to an exceeded memory limit of the current thread look for it
/** An allocation flags only the thread that makes it, without a lock; the threads that allocate nothing would not find
    the limit.  Called where the thread finds or reports a limit and where it leaves a call, never by an allocation;
    acquires the thread list's lock if a limit is exceeded; never throws
*/
DLLLOCAL void qore_sb_pass_on_over_limit();

//! As qore_sb_pass_on_over_limit(), but only if the other threads have not been told since the limit was exceeded
/** For a thread that goes on after it found a limit and can find a memory limit later; called after
    qore_sb_find_over_limit()
*/
DLLLOCAL void qore_sb_pass_on_new_over_limit();

//! Returns true if the cleanup of trusted code on this thread can go on although a memory limit is exceeded
/** Called after qore_sb_find_over_limit() returned an account; see QoreSandboxCharge::cleanupAllows().  The limit ends
    the code of the other threads of the call meanwhile: the first call after it was exceeded makes them look for it
    (see qore_sb_pass_on_over_limit())
*/
DLLLOCAL bool qore_sb_cleanup_allows();

//! Raises \c SANDBOX-MEMORY-LIMIT for an account over its limit
DLLLOCAL void qore_sb_raise_memory_limit(QoreSandboxMemoryAccount* account, ExceptionSink* xsink,
        const char* operation);

//! Returns the bytes left to the current thread within its memory limits; SIZE_MAX if no limit applies
/** For code that can do with less memory, or get along another way, if a request does not fit
*/
DLLLOCAL size_t qore_sb_available();

//! Returns the smallest memory limit in bytes that the current thread's memory is charged to; 0 if no limit applies
DLLLOCAL int64_t qore_sb_memory_limit();

//! Checks a request for \a n more bytes against the current thread's memory limits before it is allocated
/** @return 0 if the request fits (or no limit applies), -1 if it does not (\c SANDBOX-MEMORY-LIMIT is raised)
*/
DLLLOCAL int qore_sb_check_alloc(size_t n, ExceptionSink* xsink, const char* operation);

//! The largest size in bytes that qore_sb_check_large_alloc() does not check
constexpr size_t QORE_SANDBOX_UNCHECKED_BYTES = Q_SB_UNCHECKED_BYTES;

//! Checks a request as qore_sb_check_alloc() does if it is a large one
/** For operations that ordinary code makes with small sizes, such as joining a few strings.  A call that is over its
    limit already has nothing left, so a check would refuse a few bytes as well; but trusted code can go on there to
    finish its cleanup and to report its error.  A small result is charged when it is allocated, and the next
    cancellation point finds the limit

    @return 0 if the request is small or fits (or no limit applies), -1 if it does not (\c SANDBOX-MEMORY-LIMIT is
    raised)
*/
DLLLOCAL inline int qore_sb_check_large_alloc(size_t n, ExceptionSink* xsink, const char* operation) {
    return n > QORE_SANDBOX_UNCHECKED_BYTES ? qore_sb_check_alloc(n, xsink, operation) : 0;
}

//! The largest indentation in bytes that qore_sb_check_indent() does not check
/** More than the values in the report of an exception have, which ends at 250 levels (ReportLimits::MaxDepth) */
constexpr size_t QORE_SANDBOX_UNCHECKED_INDENT = 1024;

//! Checks an indentation of a list, hash or object in a text
/** An indentation is made for each element, and it grows with the nesting.  In a value with one element in each level
    no other check is made before the last level is written (each level has a QoreTextWork of its own), so an
    indentation has a much smaller bound than other sizes: what is not checked adds up to less than 1 MiB there.  The
    size of the text does not count: the report of an exception can be larger than QORE_SANDBOX_UNCHECKED_BYTES

    @return 0 or -1 as qore_sb_check_large_alloc()
*/
DLLLOCAL inline int qore_sb_check_indent(int indent, ExceptionSink* xsink) {
    return indent > 0 && static_cast<size_t>(indent) > QORE_SANDBOX_UNCHECKED_INDENT
        ? qore_sb_check_alloc(static_cast<size_t>(indent), xsink, "string formatting")
        : 0;
}

//! Counts a refusal that the caller raises itself for the sandbox with the least memory left of its limit
/** See QoreSandboxMemoryAccount::refusals; qore_sb_check_alloc() and qore_sb_raise_memory_limit() count their own
*/
DLLLOCAL void qore_sb_count_refusal();

//! Marks the current thread as over a memory limit if its call is (see qore_sb_recheck())
DLLLOCAL QORE_INTERN_NOINLINE void qore_sb_recheck_intern();

//! Lets the current thread's next cancellation point find a limit that other threads exceeded for its call (qore#10368)
/** Storage that grows in another thread, such as a text that an I/O thread receives, is charged to the call that it
    belongs to; only the thread of that call can be stopped for it, and it is not told while it waits.  Called after a
    wait.  A thread that goes on with a call after other code ran uses QoreSandboxBudgetStack::flagOverLimit() instead:
    that code can have cleared the limit bit of the thread.

    Nothing is raised here.  Never throws and takes no lock.
*/
static inline void qore_sb_recheck() {
    if (qore_sb_mem.charge) {
        qore_sb_recheck_intern();
    }
}

//! Charges the buffer of a binary value to the given charge, if it is not charged yet
DLLLOCAL void qore_sb_adopt_binary(const BinaryNode& b, QoreSandboxCharge* charge);

//! Charges the data for qore_sb_adopted()
DLLLOCAL QORE_INTERN_NOINLINE void qore_sb_adopt_intern(const QoreValue& v);

//! Charges data that an I/O thread received to the current thread's call, which takes it, and returns it (qore#10368)
/** An I/O thread serves every program, so it has no call that the data could be charged to while it arrives.

    @param v a string, a binary value, or a hash or list with such values, of which one level is charged.  A value that
    is charged already stays charged as it is, so it is never charged twice

    @return \a v

    Nothing is raised: as with any other storage, the next check of the limits finds an account that is over its limit

    @note only for data that was received for the caller, never for a value that the host gives to a sandboxed call
*/
template <class T>
DLLLOCAL QORE_INTERN_ALWAYS_INLINE T qore_sb_adopted(T v) {
    if (qore_sb_mem.charge) {
        qore_sb_adopt_intern(v);
    }
    return v;
}

//! true while the thread hands over data that an I/O thread received earlier (see QoreSandboxReceivedData)
DLLLOCAL extern thread_local constinit bool qore_sb_received_data;

//! Marks that what the library puts in a container in this scope is received data, whichever thread runs (qore#10483)
/** For code that gives data that arrived before the container was known, such as the data of a stream before its queue
    was registered, on the thread of the caller.  No %Qore code is run in the scope
*/
class QoreSandboxReceivedData {
public:
    DLLLOCAL QoreSandboxReceivedData() : old(qore_sb_received_data) {
        qore_sb_received_data = true;
    }

    DLLLOCAL ~QoreSandboxReceivedData() {
        qore_sb_received_data = old;
    }

    DLLLOCAL QoreSandboxReceivedData(const QoreSandboxReceivedData&) = delete;
    DLLLOCAL QoreSandboxReceivedData& operator=(const QoreSandboxReceivedData&) = delete;

private:
    const bool old;
};

//! Charges the data for qore_sb_adopt_put()
DLLLOCAL QORE_INTERN_NOINLINE void qore_sb_adopt_put_intern(QoreSandboxCharge* owner, const QoreValue& v);

//! Charges a value that the library puts in a Queue, a Channel or a Promise on an I/O thread to the call that created
//! the container (qore#10483)
/** An I/O thread has no call; the container belongs to the one that waits for the data.  Only for values of the
    library, never for one that %Qore code stores: the value of other code is not charged to the container's creator.

    Charged are strings, binary values, and the storage of the hashes and lists that only this value holds, in the value
    and up to four levels down.  That is as deep as the values of the library go: an error, the response in its
    argument, the fields of the response, and the values of a field that was sent more than once.  Objects are not
    followed, and neither is the \c "arg" key of an event, which has the value that the program gave for its events.

    Nothing is done on a thread that is not an I/O thread, unless it hands over received data (see
    QoreSandboxReceivedData): what it puts in a container are values of its caller.

    Storage that is charged already stays charged as it is.  The bytes charged keep the charge alive, so the value can
    outlive the container.

    @param owner the charge of the container's creator, or nullptr, where nothing is done; the container keeps it alive
    @param v the value; the caller holds no lock of the container.  Nothing is raised, no code is run and nothing is
    waited for but the leaf locks of the accounting
*/
static inline void qore_sb_adopt_put(QoreSandboxCharge* owner, const QoreValue& v) {
    if (owner) {
        qore_sb_adopt_put_intern(owner, v);
    }
}

//! The charge of the call that creates a container, for what is put in the container later (qore#10483)
/** The container's own memory is charged to it, which keeps the charge for the life of the container.  The number of
    containers is up to the code in the sandbox, so none of them takes a hold that would have to be counted.

    The first member of the container that other members can depend on, as it is to be destroyed after them
*/
class QoreSandboxContainerCharge {
public:
    //! Charges the container to the current thread's call, if that has a memory limit
    /** @param size the size of the container; not 0
    */
    DLLLOCAL explicit QoreSandboxContainerCharge(size_t size) {
        assert(size);
        record.sync(size);
    }

    DLLLOCAL ~QoreSandboxContainerCharge() {
        // can delete the charge
        record.release();
    }

    DLLLOCAL QoreSandboxContainerCharge(const QoreSandboxContainerCharge&) = delete;
    DLLLOCAL QoreSandboxContainerCharge& operator=(const QoreSandboxContainerCharge&) = delete;

    //! Returns the charge, or nullptr if the call that created the container has no memory limit
    DLLLOCAL QoreSandboxCharge* get() const {
        return record.charge;
    }

private:
    QoreSandboxChargeRecord record;
};

//! Charges the data for qore_sb_adopt_stream()
DLLLOCAL QORE_INTERN_NOINLINE void qore_sb_adopt_stream_intern(StreamBase* stream);

//! Charges the data in an output stream in memory to the current thread's call, if it is not charged yet (qore#10368)
/** Called when a method gives a stream back to its caller after an I/O thread wrote received data to it; does nothing
    for other streams
*/
static inline void qore_sb_adopt_stream(StreamBase* stream) {
    if (qore_sb_mem.charge) {
        qore_sb_adopt_stream_intern(stream);
    }
}

//! Returns the product of two sizes for a check, SIZE_MAX if it does not fit in a size_t
DLLLOCAL inline size_t qore_sb_mul(size_t a, size_t b) {
    size_t rv;
    return __builtin_mul_overflow(a, b, &rv) ? SIZE_MAX : rv;
}

//! Returns the sum of two sizes for a check, SIZE_MAX if it does not fit in a size_t
DLLLOCAL inline size_t qore_sb_add(size_t a, size_t b) {
    size_t rv;
    return __builtin_add_overflow(a, b, &rv) ? SIZE_MAX : rv;
}

//! Charges memory that is not allocated through %Qore to the current thread's sandbox charge while it exists
/** For memory that a library allocates itself for the duration of a call, such as the working memory of a key
    derivation function in OpenSSL (qore#8191): reserve() checks the request against the memory limits of the current
    thread, as for an allocation of the same size (qore_sb_check_alloc()), and charges it; the destructor releases the
    charge.  A thread without a memory limit charges nothing.
*/
class QoreSandboxMemoryReservation {
public:
    DLLLOCAL QoreSandboxMemoryReservation() = default;

    DLLLOCAL ~QoreSandboxMemoryReservation() {
        if (charge) {
            qore_sb_release(charge, charged);
        }
    }

    QoreSandboxMemoryReservation(const QoreSandboxMemoryReservation&) = delete;
    QoreSandboxMemoryReservation& operator=(const QoreSandboxMemoryReservation&) = delete;

    //! Charges \a n bytes to the current thread's charge for the life of the object, if they fit its memory limits
    /** @return 0 if the bytes were charged or no limit applies; -1 if they do not fit (\c SANDBOX-MEMORY-LIMIT is
        raised with \a operation) and nothing was charged
    */
    DLLLOCAL int reserve(size_t n, ExceptionSink* xsink, const char* operation) {
        assert(!charge);
        QoreSandboxCharge* current = qore_sb_mem.charge;
        if (!current || !n) {
            return 0;
        }
        if (qore_sb_check_alloc(n, xsink, operation)) {
            return -1;
        }
        qore_sb_charge(current, n);
        charge = current;
        charged = n;
        return 0;
    }

private:
    //! the charge, or nullptr if nothing is charged
    QoreSandboxCharge* charge = nullptr;
    //! the bytes charged
    size_t charged = 0;
};

//! Sets the sandbox charge of a binary buffer; a sparse table, since BinaryNode has no private data
/** @param current the charge for a buffer that is not charged yet and grows, or nullptr
*/
DLLLOCAL void qore_sb_binary_resize(const void* node, size_t old_size, size_t new_size, QoreSandboxCharge* current);

//! Releases the sandbox charge of a binary buffer that is freed or leaves the node
DLLLOCAL void qore_sb_binary_free(const void* node, size_t size);

//! the number of binary buffers with a sandbox charge (see qore_sb_binary_resize())
DLLLOCAL extern std::atomic<int64_t> qore_sb_binary_count;

//! Accounts a change in the size of the buffer of a binary node
static inline void qore_sb_binary_resize_check(const void* node, size_t old_size, size_t new_size) {
    if (qore_sb_mem.charge || qore_sb_binary_count.load(std::memory_order_relaxed)) {
        qore_sb_binary_resize(node, old_size, new_size, qore_sb_mem.charge);
    }
}

//! Accounts the buffer of a binary node that is freed or leaves the node
static inline void qore_sb_binary_free_check(const void* node, size_t size) {
    if (qore_sb_binary_count.load(std::memory_order_relaxed)) {
        qore_sb_binary_free(node, size);
    }
}

#endif
