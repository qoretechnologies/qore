/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  RSection.h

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

#ifndef _QORE_INTERN_RSECTION_H

#define _QORE_INTERN_RSECTION_H

#include <atomic>

#include "qore/intern/qore_var_rwlock_priv.h"

// forward references
class qore_rsection_priv;

//! Returns true if the TID belonged to a thread that does not exist in this child process created with fork()
/** TID 0 is never reported: it is the signal thread's, which a child started again gets as well, and that of every
    thread whose thread data has been destroyed.  A lock that such a thread held in the parent stays held in the copy of its object, and is never released; the TID
    is never given to another thread of the process, so a holder recorded with it is always that thread.  Called only
    where a lock is found held (a conflict or a wait), never on the path of an uncontended lock.  See
    design/fork-handlers.md, "What the child repairs".
*/
DLLLOCAL bool qore_tid_vanished_intern(int tid) noexcept;

//! true once the child handler of fork() has recorded a TID of a thread that does not exist in this process
/** Written only by the child handler, while no other thread runs, so that qore_tid_vanished() costs one load of it in a
    process that has none
*/
DLLLOCAL extern bool qore_tids_vanished;

//! see qore_tid_vanished_intern()
inline bool qore_tid_vanished(int tid) noexcept {
    return qore_tids_vanished && qore_tid_vanished_intern(tid);
}

//! The fork() generation of this process: the number of fork() calls in its ancestry that left threads behind
/** Incremented by the child handler of fork() (QoreThreadList::forkChild()) when the parent had a thread other than
    the forking thread, while no other thread runs; read without a lock.  The locks whose counts can include threads
    that do not exist in a child (qore_rsection_priv, RObject) record the generation in which a thread of the process
    last counted itself there (their fork_gen): a thread of this process makes the stamp current before it changes
    such a count, so a count with a stamp from an earlier generation counts only threads that do not exist, and is
    reset.  See design/fork-handlers.md, "Counts of vanished threads".
*/
DLLLOCAL extern unsigned qore_fork_vanished_generation;

#ifdef DEBUG
//! The number of notifications signalled (RNotifier::done()) (debug builds only); tests use it to show that a child of
//! fork() does not signal the notifications of threads that do not exist in it
DLLLOCAL extern std::atomic<int64> qore_dbg_notifications_done;
#endif

class RNotifier {
public:
    bool setp = false;
    //! the thread holding the lock this notification waits for, or -1 when only shared holders or a waiting
    //! exclusive acquisition conflicted; written under the lock's own mutex when the notification is registered
    int owner_tid = -1;
    //! the scan holding the rsection that could not be taken, or 0 when the conflicting owner is not a scan
    /** When it is set, no notification is registered: the thread waits for that scan to complete instead of for
        the rsection to be released, which happens at every rollback of the scan as well; see
        RSetHelper::RSetHelper() and design/dgc.md, "A scan waits for the scan it collided with to complete".
        Written under the lock's own mutex.
    */
    uint64_t owner_scan = 0;
    //! true when the owner (owner_tid) is a thread that does not exist in this child of fork()
    /** No notification is registered then: the lock is never released, so the scan fails instead of waiting or
        retrying (RSetHelper::failed()).  Written under the lock's own mutex.
    */
    bool owner_vanished = false;
    QoreThreadLock m;
    QoreCondition c;

    DLLLOCAL RNotifier() {
    }

    DLLLOCAL ~RNotifier() {
        assert(!setp);
    }

    DLLLOCAL void done() {
#ifdef DEBUG
        qore_dbg_notifications_done.fetch_add(1, std::memory_order_relaxed);
#endif
        AutoLocker al(m);
        assert(setp);
        setp = false;
        c.signal();
    }

    DLLLOCAL void set() {
        AutoLocker al(m);
        assert(!setp);
        setp = true;
    }

    DLLLOCAL void wait() {
        AutoLocker al(m);
        while (setp) {
            c.wait(m);
        }
    }

private:
    RNotifier(const RNotifier&) = delete;
    RNotifier& operator=(const RNotifier&) = delete;
 };

typedef std::list<RNotifier*> n_list_t;

#ifdef DEBUG
//! Called by a thread waiting for the rsection in qore_rsection_priv::tryRSectionLockNotifyWaitRead() or
//! qore_rsection_priv::upgradeReadToRSection(), with the rsection's mutex held, just before it waits (\a woken false)
//! and just after its wait returned, before it checks the rsection again (\a woken true) (debug builds only)
/** Lets a unit test order another thread's acquisition of the lock between a waiter's wakeup and its check; the hook
    may release the mutex in the second call, and must hold it again when it returns.
*/
DLLLOCAL extern std::atomic<void (*)(qore_rsection_priv* rs, QoreThreadLock& m, bool woken)> qore_rsection_wait_hook;

//! Called by a thread that has registered a notification of the release of an rsection (setNotificationIntern()), with
//! the rsection's mutex held (debug builds only)
DLLLOCAL extern std::atomic<void (*)(qore_rsection_priv* rs)> qore_rsection_notify_hook;

//! The number of locks that a child of fork() repaired (qore_rsection_priv::repairForkIntern(),
//! RObject::repairForkIntern()) (debug builds only); tests use it to show that a lock created in a child is not
//! repaired
DLLLOCAL extern std::atomic<int64> qore_dbg_fork_repairs;
#endif

// rwlock with standard read and write lock handling and special "rsection" handling
// the rsection is grabbed with the read lock but only one thread can have the rsection lock at once
// leaving other threads to read the object normally
class qore_rsection_priv : public qore_var_rwlock_priv {
public:
    DLLLOCAL qore_rsection_priv() {
        has_notify = true;
    }

    DLLLOCAL virtual ~qore_rsection_priv() {
        assert(rs_tid == -1);
        // a condition destroyed with the waiters of threads that do not exist in this child of fork() waits for them
        // for ever (glibc).  A deletion takes the write lock, whose wait drops them (repairVanishedReadersIntern()),
        // but only while a holder is counted: a waiter woken by the last holder's release just before fork() is
        // still counted in rsection_waiting, and in the condition's own count until it has run, with no holder left;
        // one load of a global in a process that has never forked.  No other thread uses the lock now, so l is not
        // taken
        if (qore_fork_vanished_generation) {
            checkForkIntern();
        }
        assert(list.empty());
    }

    // returns -1 and sets a notification if the rsection or the write lock is held by another thread; waits
    // only for scans holding the rsection in shared mode, which cannot block in turn
    /** @param scan the scan taking the rsection (RSetHelper's sequence number), or 0 for a thread that cannot wait
        for a scan to complete; recorded while it holds the rsection, so that a scan that cannot take it waits for
        that scan to complete (RNotifier::owner_scan), and only a scan with a number waits for one to complete
    */
    DLLLOCAL int tryRSectionLockNotifyWaitRead(RNotifier* rn, uint64_t scan = 0);

    //! Takes the rsection in shared mode, which excludes writers and exclusive holders but not other scans
    /** Scans read the graph; only a scan that has to change a recursive set needs the rsection to itself, and
        RSetHelper starts that scan over in exclusive mode.  Does not block: returns -1 and registers a
        notification, or records the scan holding the rsection, when the rsection cannot be taken.  See
        design/dgc.md.

        @param scan the scan taking the rsection, or 0; a scan with a number waits for a scan holding the rsection
        exclusively to complete, as in tryRSectionLockNotifyWaitRead()
    */
    DLLLOCAL int tryRSectionLockSharedNotifyWaitRead(RNotifier* rn, bool& shared, uint64_t scan = 0);

    //! Takes the rsection with the read lock held, waiting for its holder to release it
    /** @return true if the rsection was taken; false, without waiting, if it is held by a thread that does not exist
        in this child of fork(), which never releases it: the caller keeps its read lock only, and decides nothing
        about the object (see design/fork-handlers.md, "What the child repairs")
    */
    [[nodiscard]] DLLLOCAL bool upgradeReadToRSection(int tid = q_gettid()) {
        AutoLocker al(l);
        assert(write_tid == -1);

        while (rs_tid != -1 || rs_shared.load(std::memory_order_relaxed)) {
            // checked only when the rsection is held: an uncontended acquisition does not get here
            int holder = rs_tid.load(std::memory_order_relaxed);
            if (holder != -1 && qore_tid_vanished(holder)) {
                return false;
            }
            // shared holders and waiters counted before fork() do not exist in this child; see repairForkIntern()
            if (forkStale()) {
                repairForkIntern();
                continue;
            }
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

        rs_tid  = tid;
        return true;
    }

    DLLLOCAL void rSectionUnlock() {
        AutoLocker al(l);
        // the rsection can be held on top of this thread's own write lock; see
        // tryRSectionLockNotifyWaitRead()
        assert(write_tid == -1 || write_tid == q_gettid());
        assert(rs_tid == q_gettid());
        assert(readers);

        // unlock rsection
        rs_tid = -1;
        rs_scan = 0;

        // Threads that registered a notification while this thread also held the write lock cannot
        // acquire the rsection until that lock is released, and qore_var_rwlock_priv::unlock() notifies
        // them then; waking them here would only make them restart their scans and register again.
        if (write_tid == -1 && !rs_shared.load(std::memory_order_relaxed)) {
            qore_rsection_priv::notifyIntern();
        }

        // a thread waiting for the rsection can only take it once no shared holder is left; every waiter is woken,
        // see wakeRSectionWaitersIntern()
        if (rsection_waiting && !rs_shared.load(std::memory_order_relaxed)) {
            wakeRSectionWaitersIntern();
        }

        if (!--readers)
            unlock_read_signal();
    }

    //! Releases a shared rsection taken with tryRSectionLockSharedNotifyWaitRead()
    DLLLOCAL void rSectionUnlockShared() {
        AutoLocker al(l);
        assert(write_tid == -1);
        assert(rs_tid == -1);
        assert(rs_shared.load(std::memory_order_relaxed) > 0);
        assert(readers);
        // the holder made the counts current when it took the rsection (tryRSectionLockSharedNotifyWaitRead())
        assert(!forkStale());

        if (rs_shared.fetch_sub(1, std::memory_order_relaxed) == 1) {
            // the rsection is free now, so scans and threads waiting for it can take it
            qore_rsection_priv::notifyIntern();
            if (rsection_waiting) {
                wakeRSectionWaitersIntern();
            }
        }

        if (!--readers)
            unlock_read_signal();
    }

    DLLLOCAL bool hasRSectionLock(int tid = q_gettid()) {
        return rs_tid == tid;
    }

    DLLLOCAL bool checkRSectionExclusive(int tid = q_gettid()) {
        return (rs_tid == tid || write_tid == tid);
    }

    //! Returns true if the rsection is held, in either mode; for assertions only
    DLLLOCAL bool checkRSectionHeld(int tid = q_gettid()) {
        return checkRSectionExclusive(tid) || rs_shared.load(std::memory_order_relaxed) > 0;
    }

    DLLLOCAL int rSectionTid() const {
        return rs_tid;
    }

#ifdef DEBUG
    //! Reads the counts that a child of fork() can inherit from threads that do not exist in it; for tests
    DLLLOCAL void dbgForkState(int& shared, int& waiting, int& n_readers, int& notifications, bool& stale) {
        AutoLocker al(l);
        shared = rs_shared.load(std::memory_order_relaxed);
        waiting = rsection_waiting;
        n_readers = readers.load(std::memory_order_relaxed);
        notifications = static_cast<int>(list.size());
        stale = forkStale();
    }
#endif

    //! Returns true if the rsection or the write lock is held by a thread that does not exist in this child of fork()
    /** Takes no lock: a holder recorded with such a TID is never replaced, as nothing releases it, and any other
        holder is not vanished.
    */
    DLLLOCAL bool heldByVanishedThread() const {
        int holder = rs_tid.load(std::memory_order_relaxed);
        if (holder != -1 && qore_tid_vanished(holder)) {
            return true;
        }
        holder = write_tid.load(std::memory_order_relaxed);
        return holder != -1 && qore_tid_vanished(holder);
    }

protected:
    //! the generation (qore_fork_vanished_generation) in which a thread of this process last counted itself here
    /** Written under l.  A stamp from an earlier generation means that rs_shared, rsection_waiting, rsection_cond's
        waiters and list count only threads that do not exist in this child of fork() (forkStale(),
        repairForkIntern()).  16 bits, in the padding after the base class, so that the lock does not grow; it wraps
        after 65536 nested generations of fork(), when a stale stamp could be taken as current again (accepted).  A new
        lock has no counts, so it starts current: a lock created in a child of fork() is never repaired.
        qore_fork_vanished_generation is only written in the child handler of fork(), before the child has another
        thread, so a plain load is enough.
    */
    uint16_t fork_gen = static_cast<uint16_t>(qore_fork_vanished_generation);

    // tid of thread holding the rsection lock
    // atomic because it is read without lock in hasRSectionLock() and checkRSectionExclusive()
    std::atomic_int rs_tid{-1};

    //! the scan that took the rsection exclusively, or 0 if it is not held or is held by anything else
    /** Anything else is a dereference deciding a verdict, or a thread that held the rsection or the write lock before
        its scan started; a scan that collides with one of those waits for the rsection to be released, as that holder
        can be waiting for the colliding scan's thread.  Written and read under l.
    */
    uint64_t rs_scan = 0;

    // number of threads waiting on the rsection lock
    int rsection_waiting = 0;

    // the number of scans holding the rsection in shared mode; they exclude writers and exclusive holders
    // but not each other
    // written under l; atomic because checkRSectionHeld() reads it without l
    std::atomic_int rs_shared{0};

    //! the condition that threads waiting for the rsection (rsection_waiting) wait on; see wakeRSectionWaitersIntern()
    QoreCondition rsection_cond;

    //! Wakes every thread waiting for the rsection, which has just become free; called with l held
    /** All of them are woken, not one, because a woken waiter does not always take the rsection: one in
        tryRSectionLockNotifyWaitRead() that finds the write lock or the rsection taken by another thread between the
        release and its wakeup registers a notification and returns -1, and a single wakeup would end with it.  The
        waiters left asleep would then wait for an rsection that is free and that nothing releases again, and since
        they keep rsection_waiting set, tryRSectionLockSharedNotifyWaitRead() would refuse every scan of the object
        from then on (qore#7717).  Every woken waiter checks its condition again under l and waits again if it still
        cannot proceed; a write lock taken in the meantime cannot leave one asleep, as a writer takes the lock only
        when no reader is left, and a waiter only sleeps while the rsection is held, which needs a read lock.

        Called only when rsection_waiting is set, so an uncontended release does not touch the condition.
    */
    DLLLOCAL void wakeRSectionWaitersIntern() {
        assert(rsection_waiting);
        // the waiters counted before fork() do not exist in this child, and a broadcast to them can wait for ever
        // (glibc): the condition is initialized again instead
        if (forkStale()) {
            repairForkIntern();
            return;
        }
        rsection_cond.broadcast();
    }

    //! Returns true if the counts of this lock can include threads that do not exist in this child of fork()
    /** True when no thread of this process has counted itself in the lock since the fork() (see fork_gen); called with
        l held, where a thread is about to count itself, to wait or to wake the waiters.  One load of a global and one
        of a member in a process that has never forked.
    */
    DLLLOCAL bool forkStale() const {
        return fork_gen != static_cast<uint16_t>(qore_fork_vanished_generation);
    }

    //! Makes the counts current if a thread of this process has not counted itself in the lock since fork()
    DLLLOCAL void checkForkIntern() {
        if (forkStale()) {
            repairForkIntern();
        }
    }

    //! Drops the shared holds, waiters and notifications of the threads that do not exist in this child of fork()
    /** Called with l held when forkStale() is true: every thread of this process that counted itself in the lock made
        the stamp current first, so everything counted was counted by a thread that does not exist (the forking thread
        holds no rsection in shared mode, does not wait for one and has no notification registered while it calls
        fork(): it is not in a scan; see scan_slots_fork_child()).  The shared holds were scans, which only read the
        graph, so their read locks are released too.  The waiters' condition is initialized again rather than
        broadcast to, and their notifications, on their own stacks, are dropped without being touched.  Out of line, as
        it is only reached in a child of fork(); see design/fork-handlers.md, "Counts of vanished threads".
    */
    DLLLOCAL void repairForkIntern() noexcept;

    //! Releases the read locks of shared holders that do not exist in this child of fork() before a writer waits
    /** @return true if anything was repaired, so that the writer tries to take the lock again
    */
    DLLLOCAL virtual bool repairVanishedReadersIntern() noexcept override {
        if (!forkStale()) {
            return false;
        }
        repairForkIntern();
        return true;
    }

    // list of ObjectRSetHelper objects for notifications for rsection management
    n_list_t list;

    // notify rsection threads that the rsection lock has been released
    DLLLOCAL virtual void notifyIntern() override {
        if (list.empty()) {
            return;
        }
        // the notifications of threads that do not exist in this child of fork() are dropped, not signalled
        if (forkStale()) {
            repairForkIntern();
            return;
        }
        for (n_list_t::iterator i = list.begin(), e = list.end(); i != e; ++i) {
            (*i)->done();
        }
        list.clear();
    }

    DLLLOCAL void setNotificationIntern(RNotifier* rn) {
        assert(write_tid != -1 || rs_tid != -1 || rs_shared.load(std::memory_order_relaxed) || rsection_waiting);
        checkForkIntern();
        list.push_back(rn);
        rn->owner_tid = write_tid != -1 ? write_tid : rs_tid;
        rn->owner_scan = 0;
        rn->owner_vanished = false;
        rn->set();
#ifdef DEBUG
        if (auto hook = qore_rsection_notify_hook.load(std::memory_order_acquire)) {
            hook(this);
        }
#endif
        //printd(5, "qrp::sNI t: %p r: %p\n", this, rn);
    }

    //! Records a conflict with another scan, or registers a notification for any other conflict
    /** A scan that holds the rsection exclusively is waited for until it completes rather than until it releases the
        rsection, which it does at every rollback too: waking on a rollback restarts the waiting scan beside the scan
        it collided with, and scans of one graph from different roots that keep doing that never complete.  See
        design/dgc.md, "A scan waits for the scan it collided with to complete".

        A holder that does not exist in this child of fork() is recorded instead (setVanishedConflictIntern()): it
        never releases the lock nor completes its scan.

        @param rn the notification of the scan that could not take the rsection
        @param scan that scan's number, or 0 if its thread cannot wait for a scan to complete, as it has no scan
        slot; it then waits for the release
    */
    DLLLOCAL void setConflictIntern(RNotifier* rn, uint64_t scan) {
        int owner = write_tid != -1 ? write_tid.load(std::memory_order_relaxed) : rs_tid.load(std::memory_order_relaxed);
        if (owner != -1 && qore_tid_vanished(owner)) {
            setVanishedConflictIntern(rn, owner);
            return;
        }
        if (scan && write_tid == -1 && rs_tid != -1 && rs_scan) {
            rn->owner_tid = rs_tid;
            rn->owner_scan = rs_scan;
            rn->owner_vanished = false;
            return;
        }
        setNotificationIntern(rn);
    }

    //! Records a conflict with a holder that does not exist in this child of fork(); called with l held
    /** No notification is registered, as the lock is never released; the scan fails (RSetHelper::failed()).  Out of
        line, as it is only reached in a child of fork().
    */
    DLLLOCAL void setVanishedConflictIntern(RNotifier* rn, int owner);

private:
    qore_rsection_priv(const qore_rsection_priv&) = delete;
    qore_rsection_priv& operator=(const qore_rsection_priv&) = delete;
};

class RSectionLock : public QoreVarRWLock {
public:
    DLLLOCAL RSectionLock() : QoreVarRWLock(new qore_rsection_priv) {
    }

    DLLLOCAL ~RSectionLock() {
    }

    // does not block under any circumstances, returns -1 if the lock cannot be acquired and sets a notification
    DLLLOCAL int tryRSectionLockNotifyWaitRead(RNotifier* rn, uint64_t scan = 0) {
        assert(priv->write_tid >= -1);
        return static_cast<qore_rsection_priv*>(priv)->tryRSectionLockNotifyWaitRead(rn, scan);
    }

    DLLLOCAL int tryRSectionLockSharedNotifyWaitRead(RNotifier* rn, bool& shared, uint64_t scan = 0) {
        assert(priv->write_tid >= -1);
        return static_cast<qore_rsection_priv*>(priv)->tryRSectionLockSharedNotifyWaitRead(rn, shared, scan);
    }

    DLLLOCAL void rSectionUnlock() {
        assert(priv->write_tid >= -1);
        static_cast<qore_rsection_priv*>(priv)->rSectionUnlock();
    }

    DLLLOCAL void rSectionUnlockShared() {
        assert(priv->write_tid >= -1);
        static_cast<qore_rsection_priv*>(priv)->rSectionUnlockShared();
    }

    DLLLOCAL bool hasRSectionLock(int tid = q_gettid()) {
        assert(priv->write_tid >= -1);
        return static_cast<qore_rsection_priv*>(priv)->hasRSectionLock(tid);
    }

    DLLLOCAL bool checkRSectionExclusive(int tid = q_gettid()) {
        assert(priv->write_tid >= -1);
        return static_cast<qore_rsection_priv*>(priv)->checkRSectionExclusive(tid);
    }

    DLLLOCAL bool checkRSectionHeld(int tid = q_gettid()) {
        assert(priv->write_tid >= -1);
        return static_cast<qore_rsection_priv*>(priv)->checkRSectionHeld(tid);
    }

    //! returns true if the thread holds the write lock (qore#7745)
    DLLLOCAL bool hasWriteLock(int tid = q_gettid()) const {
        return priv->write_tid == tid;
    }

    //! see qore_rsection_priv::upgradeReadToRSection()
    [[nodiscard]] DLLLOCAL bool upgradeReadToRSection(int tid = q_gettid()) {
        assert(priv->write_tid >= -1);
        return static_cast<qore_rsection_priv*>(priv)->upgradeReadToRSection(tid);
    }

    DLLLOCAL int rSectionTid() const {
        assert(priv->write_tid >= -1);
        return static_cast<qore_rsection_priv*>(priv)->rSectionTid();
    }

    //! Returns true if the write lock is held by a thread that does not exist in this child of fork()
    /** Takes no lock, as qore_rsection_priv::heldByVanishedThread(); qore_tid_vanished() is only called when the
        write lock is held, when a read lock would wait anyway.
    */
    DLLLOCAL bool writeLockedByVanishedThread() const {
        int holder = priv->write_tid.load(std::memory_order_relaxed);
        return holder != -1 && qore_tid_vanished(holder);
    }

    //! see qore_rsection_priv::heldByVanishedThread()
    DLLLOCAL bool heldByVanishedThread() const {
        return static_cast<const qore_rsection_priv*>(priv)->heldByVanishedThread();
    }
};

//! Takes an object's read lock and then its rsection, for a dereference that decides the object's fate
/** The read lock is not taken when a thread that does not exist in this child of fork() holds the write lock, which it
    never releases; acquireRSection() then fails, and the caller decides nothing (see design/fork-handlers.md, "What
    the child repairs").
*/
class QoreSafeRSectionReadLocker : private QoreSafeVarRWReadLocker {
public:
    DLLLOCAL QoreSafeRSectionReadLocker(RSectionLock& n_l)
            : QoreSafeVarRWReadLocker(n_l, !n_l.writeLockedByVanishedThread()), has_rsection(false) {
    }

    DLLLOCAL ~QoreSafeRSectionReadLocker() {
        if (locked && has_rsection) {
            static_cast<RSectionLock*>(l)->rSectionUnlock();
            locked = false;
        }
    }

    //! Takes the rsection; returns false if a thread that does not exist in this child of fork() holds it
    /** or holds the write lock; the read lock, if taken, is still held then, and released as usual; see
        qore_rsection_priv::upgradeReadToRSection()
    */
    [[nodiscard]] DLLLOCAL bool acquireRSection(int tid = q_gettid()) {
        // the read lock was not taken, as a thread that does not exist in this process holds the write lock
        if (!locked) {
            return false;
        }
        if (!static_cast<RSectionLock*>(l)->upgradeReadToRSection(tid)) {
            return false;
        }
        has_rsection = true;
        return true;
    }

    //! unlocks the object and updates the locked flag, assumes that the lock is held
    DLLLOCAL void unlock() {
        assert(locked);
        locked = false;

        if (has_rsection) {
            static_cast<RSectionLock*>(l)->rSectionUnlock();
        } else {
            l->unlock();
        }
    }

private:
    bool has_rsection;
};

//! Holds an object's rsection while it exists, unless a thread that does not exist in this child of fork() holds it
/** or holds the write lock (see hasRSection()); see QoreSafeRSectionReadLocker
*/
class QoreRSectionLocker : private QoreSafeVarRWReadLocker {
public:
    DLLLOCAL QoreRSectionLocker(RSectionLock& n_l)
            : QoreSafeVarRWReadLocker(n_l, !n_l.writeLockedByVanishedThread()),
            has_rsection(locked && static_cast<RSectionLock*>(l)->upgradeReadToRSection()) {
    }

    DLLLOCAL ~QoreRSectionLocker() {
        // without the rsection, only the read lock is held, if any, which the base class releases
        if (has_rsection) {
            static_cast<RSectionLock*>(l)->rSectionUnlock();
            locked = false;
        }
    }

    //! Returns false if the rsection or the write lock is held by a thread that does not exist in this child of fork()
    /** Only the read lock is held then, if the write lock is free; see qore_rsection_priv::upgradeReadToRSection()
    */
    DLLLOCAL bool hasRSection() const {
        return has_rsection;
    }

private:
    bool has_rsection;
};

#endif
