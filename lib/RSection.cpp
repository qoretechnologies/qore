/* -*- indent-tabs-mode: nil -*- */
/*
  RSection.cpp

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

#include <qore/Qore.h>
#include <qore/intern/RSection.h>

#ifdef DEBUG
std::atomic<void (*)(qore_rsection_priv* rs, QoreThreadLock& m, bool woken)> qore_rsection_wait_hook{nullptr};
std::atomic<void (*)(qore_rsection_priv* rs)> qore_rsection_notify_hook{nullptr};
std::atomic<int64> qore_dbg_fork_repairs{0};
std::atomic<int64> qore_dbg_notifications_done{0};
#endif

// the stamp is in the padding after the base class, so that the lock does not grow: the members of qore_rsection_priv
// after fork_gen, in the same order
namespace {
struct RSectionLayoutWithoutStamp : public qore_var_rwlock_priv {
    std::atomic_int rs_tid{-1};
    uint64_t rs_scan = 0;
    int rsection_waiting = 0;
    std::atomic_int rs_shared{0};
    QoreCondition rsection_cond;
    n_list_t list;
};
}
#ifndef _MSC_VER
static_assert(sizeof(qore_rsection_priv) == sizeof(RSectionLayoutWithoutStamp),
    "qore_rsection_priv::fork_gen must fit in the padding after qore_var_rwlock_priv");
#endif

void qore_rsection_priv::repairForkIntern() noexcept {
    assert(forkStale());
#ifdef DEBUG
    qore_dbg_fork_repairs.fetch_add(1, std::memory_order_relaxed);
#endif
    int shared = rs_shared.load(std::memory_order_relaxed);
    // An exclusive rsection holder (rs_tid != -1) holds one read lock of its own; if it is a vanished thread,
    // it stays recorded so scans and deletions see it as held (fork-vanished-rsection.qtest).  Every other
    // read lock (shared rsections and plain read locks) belonged to vanished parent threads: no thread of this
    // child takes a plain read lock on a stale r-section lock without repairing it first (tryReadFast() ->
    // rdlock()/tryrdlock(), qore#10067).
    int keep_readers = rs_tid.load(std::memory_order_relaxed) != -1 ? 1 : 0;
    int cur_readers = readers.load(std::memory_order_relaxed);
    int dropped_readers = cur_readers > keep_readers ? cur_readers - keep_readers : 0;
    printd(5, "qore_rsection_priv::repairForkIntern() this: %p generation %d -> %u: dropping %d reader(s) "
        "(%d shared hold(s)), %d waiter(s) and %d notification(s) of threads that do not exist in this process\n",
        this, (int)fork_gen.load(std::memory_order_relaxed), qore_fork_vanished_generation, dropped_readers,
        shared, rsection_waiting, (int)list.size());
    if (dropped_readers) {
        readers.fetch_sub(dropped_readers, std::memory_order_seq_cst);
    }
    if (shared) {
        rs_shared.store(0, std::memory_order_relaxed);
    }
    if (rsection_waiting) {
        rsection_waiting = 0;
        qore_condition_ops(rsection_cond).reinitAfterFork();
    }
    // those of the read and the write lock
    dropVanishedWaitersIntern();
    // the notifications are on the stacks of the threads that registered them; they are not touched
    list.clear();
    // release store pairs with the acquire load in tryReadFast() so any reader that sees the current generation
    // observes the repaired reader count (qore#10067)
    fork_gen.store(static_cast<uint16_t>(qore_fork_vanished_generation), std::memory_order_release);
}

void qore_rsection_priv::setVanishedConflictIntern(RNotifier* rn, int owner) {
    printd(5, "qore_rsection_priv::setVanishedConflictIntern() this: %p holder TID %d does not exist in this "
        "process\n", this, owner);
    rn->owner_tid = owner;
    rn->owner_scan = 0;
    rn->owner_vanished = true;
}

// does not block if the rsection cannot be acquired, returns -1 if the lock cannot be acquired and sets a notification
int qore_rsection_priv::tryRSectionLockNotifyWaitRead(RNotifier* rn, uint64_t scan) {
    assert(has_notify);

    int tid = q_gettid();

    AutoLocker al(l);

    // if we already have the rsection, then return
    if (rs_tid == tid) {
        return 0;
    }

    // The write lock is strictly stronger than the rsection: it excludes every reader, every writer and
    // every other rsection holder, so a thread holding it already has the exclusive access the rsection
    // grants, and checkRSectionExclusive() treats the two as equivalent.  Take the rsection directly
    // instead of registering a notification: the only thread that could ever release this write lock is
    // the caller, which is about to roll the scan back and wait, so a notification here is a wait for
    // ourselves that nothing can end.  This is reachable whenever code holding an object's write lock
    // runs Qore code that dereferences an object in the same recursive set - a destructor run from an
    // lvalue operation, for example.  The read count is balanced by the matching rSectionUnlock() and
    // cannot admit another thread while the write lock is held.  The rsection is held under a lock that
    // the thread took before its scan, so it is not recorded as the scan's (rs_scan).
    if (write_tid == tid) {
        ++readers;
        rs_tid = tid;
        return 0;
    }

    while (true) {
        // If another thread owns the write lock or the rsection, abort this scan and retry after that owner
        // releases it, or after the scan holding it completes.  RSet scanning calls this while holding RSet read
        // locks; blocking for one of those owners can deadlock with a writer that needs to invalidate the same
        // RSet.
        if (write_tid != -1 || rs_tid != -1) {
            setConflictIntern(rn, scan);
            return -1;
        }

        if (!rs_shared.load(std::memory_order_relaxed)) {
            checkForkIntern();
            break;
        }

        // shared holders and waiters counted before fork() do not exist in this child; see repairForkIntern()
        if (forkStale()) {
            repairForkIntern();
            continue;
        }

        // Shared holders are scans, and a scan never blocks: it releases every lock it holds before waiting,
        // and it never takes an RSet write lock, so waiting for the shared holders to leave always ends.
        // Waiting is also what keeps a scan that has to change a recursive set from being starved: while
        // rsection_waiting is set, tryRSectionLockSharedNotifyWaitRead() admits no new scan.  The last shared
        // holder wakes every waiter, as the waiter woken can find the lock taken by another thread and return
        // below; see wakeRSectionWaitersIntern().
        ++rsection_waiting;
#ifdef DEBUG
        if (auto hook = qore_rsection_wait_hook.load()) {
            hook(this, l, false);
        }
#endif
        rsection_cond.wait(l);
#ifdef DEBUG
        if (auto hook = qore_rsection_wait_hook.load()) {
            hook(this, l, true);
        }
#endif
        --rsection_waiting;
    }

    // grab the read lock
    ++readers;

    // grab the rsection
    rs_tid = tid;
    rs_scan = scan;
    return 0;
}

// does not block if the rsection cannot be taken in shared mode, returns -1 and sets a notification
int qore_rsection_priv::tryRSectionLockSharedNotifyWaitRead(RNotifier* rn, bool& shared, uint64_t scan) {
    assert(has_notify);

    int tid = q_gettid();
    shared = false;

    AutoLocker al(l);

    // an rsection that this thread already holds is not taken again, and the caller does not release it
    if (rs_tid == tid) {
        return 0;
    }

    // a write lock held by this thread is stronger than the rsection; see
    // tryRSectionLockNotifyWaitRead() for why the rsection is granted directly rather than waited for
    if (write_tid == tid) {
        ++readers;
        rs_tid = tid;
        return 0;
    }

    // this thread counts itself as a shared holder below, or waits for a holder: the counts of threads that do not
    // exist in this child of fork() are dropped first (repairForkIntern()), so that a waiter of such a thread does not
    // refuse the rsection; one load of a global and one of a member in a process that has never forked
    checkForkIntern();

    // A shared holder excludes a writer and an exclusive rsection holder, so a thread already waiting for
    // the rsection must not be overtaken by an unbounded stream of scans: a dereference deciding whether a
    // recursive set can be collected waits there, and starving it would stop collection altogether.
    if (write_tid != -1 || rs_tid != -1 || rsection_waiting) {
        setConflictIntern(rn, scan);
        return -1;
    }

    // grab the read lock and the rsection in shared mode
    ++readers;
    rs_shared.fetch_add(1, std::memory_order_relaxed);
    shared = true;
    return 0;
}
