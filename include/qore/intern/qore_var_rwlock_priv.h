/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_var_rwlock_priv.h

    internal read-write lock for variables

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

#ifndef _QORE_VAR_RWLOCK_PRIV_H
#define _QORE_VAR_RWLOCK_PRIV_H

#include <atomic>
#include "qore/intern/QoreProgramObjectLockOps.h"

// forward reference
class qore_var_rwlock_priv;

//! Returns true if the TID belonged to a thread that does not exist in this child process created with fork()
/** TID 0 is never reported: it is the signal thread's, which a child started again gets as well, and that of every
    thread whose thread data has been destroyed.  A lock that such a thread held in the parent stays held in the copy
    of its object, and is never released; the TID is never given to another thread of the process, so a holder
    recorded with it is always that thread.  Called only where a lock is found held (a conflict or a wait), never on
    the path of an uncontended lock.  See design/fork-handlers.md, "What the child repairs".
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

//! Incremented by QoreThreadList::forkChild() when a fork() leaves other threads behind (see RSection.h)
DLLLOCAL extern unsigned qore_fork_vanished_generation;

#ifdef DEBUG
//! the number of lvalue write locks that the current thread holds (qore#7391)
/** Counts the write locks of the locks of lvalues (QoreVarRWLock: the locks of objects, global and static variables
    and closure-bound variables), not those of the public QoreRWLock, which uses the same implementation for other
    data (see qore_var_rwlock_priv::kind).  A reference element is bound with no lvalue lock held
    (qore_reference_bind_unlocked(), QoreBindRetry::again()), which asserts that it is zero.

    The count is not reset in a child process made with fork(): the forking thread is the one left in the child, and it
    still holds the lvalue locks that it held in the parent, which are not initialized again; the QoreRWLock locks that
    the fork handlers hold and initialize again in the child are not counted.
*/
DLLLOCAL extern thread_local constinit int qore_lvalue_write_locks_held;

//! the number of locks of lvalues that the current thread waited for or took with the write lock of another one held
/** Two threads that do this in a different order wait for each other for ever (qore#9672); a test reads and resets the
    count with dbg_lvalue_nested_locks().  Locks taken with a try, which never wait, are not counted.
*/
DLLLOCAL extern thread_local constinit int qore_lvalue_nested_locks;

//! called by the current thread, with the lock's mutex held, each time before it waits for a lock (qore#10075)
/** A thread that then takes the mutex knows that this one waits: the wait releases it
*/
DLLLOCAL extern thread_local constinit void (*qore_var_rwlock_wait_hook)(qore_var_rwlock_priv*);
#endif

//! What a qore_var_rwlock_priv is for
enum class QoreRWLockKind : uint8_t {
    //! the lock of an lvalue (QoreObject::rml, ClosureVarValue::rwl, Var::rwl, QoreVarInfo::rwl): no thread calls
    //! fork() with a read lock held, but it can hold the write lock then
    Lvalue,
    //! a public QoreRWLock: the thread that calls fork() can hold it either way, so its holds are kept in the child
    Public,
    //! a QoreRWLock of the library that no thread holds while it calls fork(), and whose data a vanished writer can
    //! have left half changed: the write lock of such a writer is kept (writeLockedByVanishedThread())
    Internal,
    //! as Internal, but its data is only changed while a lock that fork() waits for is held as well
    //! (qore_cache_stripe_lock()): the child gets the data complete, and no hold is kept
    InternalStriped,
};

//! Read-write lock with a read path that takes no lock at all
/** This lock guards every object's members, every global and closure-bound variable and the public QoreRWLock and
    QoreVarRWLock, so every member or variable read takes and releases its read lock.  Readers only increment and
    decrement an atomic count; the mutex (l) is taken by writers, by the r-section, and by readers only when a writer
    holds, or is taking, the lock.

    The reader and a writer meet in a Dekker handshake: a reader increments readers and then loads write_claim; a
    writer, holding l, stores write_claim and then loads readers, all sequentially consistent.  So either the
    reader sees the writer and backs out to wait on l, or the writer sees the reader and waits for it to leave.
    A writer that finds readers drops its claim again before it releases l to wait, so readers keep their
    preference over waiting writers, which is what allows a thread holding the read lock to take it again (see
    lib/QoreRWLock.cpp); under l, write_claim is set exactly when write_tid is.
*/
class qore_var_rwlock_priv {
public:
    QoreThreadLock l;
    //! the TID of the thread holding the write lock, or -1; written under l
    /** Atomic because unlock() reads it without l to tell a write unlock from a read unlock: while it is set, no other
        thread holds the lock, since a writer only takes the lock once no reader is left.
    */
    std::atomic_int write_tid{-1};
    //! the number of read locks held, counting the one under an r-section; readers change it with no lock
    std::atomic_int readers{0};
    //! the number of threads waiting for a writer to release the lock; written and read under l
    int read_waiting = 0;
    //! the number of threads waiting for the write lock; incremented under l BEFORE the readers are checked
    /** Atomic because the last reader to leave reads it without l after its decrement, to know whether a writer has
        to be woken; one of them always sees the other.
    */
    std::atomic_int write_waiting{0};
    //! set while a writer holds the lock or is checking whether it can take it; written under l
    std::atomic_bool write_claim{false};
    QoreCondition write_cond,
        read_cond;
    bool has_notify = false;
    //! what the lock is for: the write locks of lvalues are counted in qore_lvalue_write_locks_held (qore#7391), and
    //! the kind decides what a child of fork() keeps of the holds counted before it (qore#10067, qore#10075)
    QoreRWLockKind kind = QoreRWLockKind::Lvalue;
    //! the generation (qore_fork_vanished_generation) in which a thread of this process last repaired or counted itself
    //! here (qore#8349, qore#10067); fits in the tail padding of qore_var_rwlock_priv without growing the object
    std::atomic<uint16_t> fork_gen{static_cast<uint16_t>(qore_fork_vanished_generation)};

    //! creates and initializes the lock
    DLLLOCAL qore_var_rwlock_priv() {
        //printd(5, "qore_var_rwlock_priv::qore_var_rwlock_priv() this: %p\n", this);
    }

    //! destroys the lock
    DLLLOCAL virtual ~qore_var_rwlock_priv() {
        // a condition destroyed with the waiters of threads that do not exist in this child of fork() waits for them
        // for ever (glibc); one load of a global in a process that has never forked.  No other thread uses the lock
        // now, and a vanished thread can hold l, so l is not taken (qore#10075)
        if (qore_fork_vanished_generation && forkStale()) {
            dropVanishedWaitersIntern();
        }
        //printd(5, "qore_var_rwlock_priv::~qore_var_rwlock_priv() this: %p\n", this);
    }

    //! grabs the write lock
    DLLLOCAL void wrlock() {
        int tid = q_gettid();
        assert(tid >= 0);
        AutoLocker al(l);
        assert(tid != write_tid);
        // before this thread counts itself beside waiters that do not exist
        checkForkIntern();

        // announced before the readers are checked, so the last reader to leave cannot miss it; see unlockRead()
        ++write_waiting;
        while (!tryClaimWriteIntern(tid)) {
#ifdef DEBUG
            if (qore_var_rwlock_wait_hook) {
                qore_var_rwlock_wait_hook(this);
            }
#endif
            write_cond.wait(l);
        }
        --write_waiting;
    }

    //! tries to grab the write lock; does not block if unsuccessful; returns 0 if successful
    DLLLOCAL int trywrlock() {
        int tid = q_gettid();
        assert(tid >= 0);
        AutoLocker al(l);
        assert(tid != write_tid);
        checkForkIntern();
        return tryClaimWriteIntern(tid) ? 0 : -1;
    }

    //! unlocks the lock (assumes the lock is locked)
    /** releases the write lock if one is held, otherwise releases a read lock
    */
    DLLLOCAL void unlock() {
        // A held write lock excludes all readers and all other writers, so it can only belong to
        // the calling thread; test for it directly instead of comparing the current TID to
        // write_tid.  q_gettid() returns 0 once the calling thread's data has been destroyed, and
        // locks are still grabbed while objects in the static namespace are destroyed, so the
        // comparison would fail for the write owner in exactly that window and take the read
        // branch instead: an abort on the assertion below in debug builds, and a corrupted reader
        // count that hangs every later writer in release builds.
        //
        // A read lock is released with no lock at all (unlockRead()); write_tid can be read without l here because
        // while it is set no other thread holds the lock.
        if (write_tid.load(std::memory_order_relaxed) == -1) {
            unlockRead();
            return;
        }

        AutoLocker al(l);
        assert(write_tid == -1 || !q_gettid() || write_tid == q_gettid());
        assert(write_tid != -1);
        write_tid.store(-1, std::memory_order_relaxed);
#ifdef DEBUG
        if (kind == QoreRWLockKind::Lvalue) {
            assert(qore_lvalue_write_locks_held > 0);
            --qore_lvalue_write_locks_held;
        }
#endif
        // releases the lock to readers taking it with no lock: the store is sequentially consistent, so the data
        // written under the write lock is visible to a reader that sees the claim cleared
        write_claim.store(false, std::memory_order_seq_cst);
        // this thread can have taken the lock before fork(): the waiters counted then do not exist in the child
        checkForkIntern();
        if (has_notify) {
            notifyIntern();
        }

        unlock_signal();
    }

    //! grabs the read lock
    DLLLOCAL void rdlock() {
        if (tryReadFast()) {
            return;
        }

        AutoLocker al(l);
        assert(write_tid != q_gettid());
        // in a child of fork(), what vanished threads left is dropped before a live reader is counted
        checkForkIntern();
        while (write_tid != -1) {
            ++read_waiting;
#ifdef DEBUG
            if (qore_var_rwlock_wait_hook) {
                qore_var_rwlock_wait_hook(this);
            }
#endif
            read_cond.wait(l);
            --read_waiting;
        }

        // no writer can claim the lock while l is held
        readers.fetch_add(1, std::memory_order_seq_cst);
    }

    //! tries to grab the read lock; does not block if unsuccessful; returns 0 if successful
    /** The write lock held by the current thread is busy as well, unlike for rdlock(), which would wait for itself:
        code that cannot know whether its thread holds the lock (the value visitors of the registration checks, which
        run Qore code that can be called with the lock held) tries it and fails closed (qore#7848)
    */
    DLLLOCAL int tryrdlock() {
        if (tryReadFast()) {
            return 0;
        }

        AutoLocker al(l);
        checkForkIntern();
        if (write_tid != -1) {
            return -1;
        }

        readers.fetch_add(1, std::memory_order_seq_cst);
        return 0;
    }

    //! Releases a read lock with no lock at all, waking a waiting writer if this was the last reader
    DLLLOCAL void unlockRead() {
        assert(readers.load(std::memory_order_relaxed) > 0);
        // The writer's half of this handshake is in wrlock(): it increments write_waiting and then checks for
        // readers.  The decrement comes first here and write_waiting is loaded after it, both sequentially
        // consistent, so if the writer saw this reader, this reader sees the writer and wakes it.
        if (readers.fetch_sub(1, std::memory_order_seq_cst) == 1
            && write_waiting.load(std::memory_order_seq_cst)) {
            AutoLocker al(l);
            // the read lock of a public QoreRWLock can have been taken before fork(): see unlock()
            checkForkIntern();
            unlock_read_signal();
        }
    }

    //! initializes the lock again, unlocked and without waiters, in a child process created with fork()
    /** Only the thread that called fork() exists in the child: the holds and waits of the other threads are gone
    */
    DLLLOCAL void reinitAfterFork() {
        write_tid.store(-1, std::memory_order_relaxed);
        readers.store(0, std::memory_order_relaxed);
        read_waiting = 0;
        write_waiting.store(0, std::memory_order_relaxed);
        write_claim.store(false, std::memory_order_relaxed);
        fork_gen.store(static_cast<uint16_t>(qore_fork_vanished_generation), std::memory_order_relaxed);
        qore_condition_ops(write_cond).reinitAfterFork();
        qore_condition_ops(read_cond).reinitAfterFork();
        l.reinitAfterFork();
    }

    DLLLOCAL void unlock_signal() {
        if (write_waiting) {
            write_cond.signal();
        } else if (read_waiting) {
            read_cond.broadcast();
        }
    }

    DLLLOCAL void unlock_read_signal() {
        //assert(!read_waiting);
        if (write_waiting) {
            write_cond.signal();
        }
    }

    DLLLOCAL static qore_var_rwlock_priv* get(QoreVarRWLock& l) {
        return l.priv;
    }

    //! Returns true if the write lock is held by a thread that does not exist in this child of fork()
    /** Takes no lock: a holder recorded with such a TID is never replaced
    */
    DLLLOCAL bool writeLockedByVanishedThread() const {
        int holder = write_tid.load(std::memory_order_relaxed);
        return holder != -1 && qore_tid_vanished(holder);
    }

protected:
    //! Returns true if the counts of this lock can include threads that do not exist in this child of fork()
    /** Called with l held (relaxed load is sufficient under l). */
    DLLLOCAL bool forkStale() const {
        return fork_gen.load(std::memory_order_relaxed) != static_cast<uint16_t>(qore_fork_vanished_generation);
    }

    //! Lock-free acquire check of fork_gen for tryReadFast(); pairs with the release store in repairForkIntern()
    DLLLOCAL bool forkStaleAcquire() const {
        return fork_gen.load(std::memory_order_acquire) != static_cast<uint16_t>(qore_fork_vanished_generation);
    }

    //! Takes the read lock with no lock at all; returns false if a writer holds or is taking it
    DLLLOCAL bool tryReadFast() {
        // In a child of fork() that left threads behind, a stale lock can still count read locks and waiters of
        // vanished threads: fall back to the slow path once to repair and stamp fork_gen before counting a live
        // reader (qore#10067, qore#10075).  In a process that has never forked, this is one load
        // of a global.
        if (qore_fork_vanished_generation) [[unlikely]] {
            if (forkStaleAcquire()) {
                return false;
            }
        }
        // a writer holding the lock is seen before the count is touched
        if (write_claim.load(std::memory_order_acquire)) {
            return false;
        }
        // the reader's half of the handshake: increment, then check for a writer (see wrlock())
        readers.fetch_add(1, std::memory_order_seq_cst);
        if (!write_claim.load(std::memory_order_seq_cst)) {
            return true;
        }
        // a writer holds the lock or is checking whether it can take it: back out, and wake it if it saw this
        // reader and is now waiting for it
        unlockRead();
        return false;
    }

    //! Takes the write lock if no other thread holds it; called with l held
    /** Returns false if a writer holds it or readers are left, in which case the claim is dropped again: the
        caller waits on write_cond, and the last reader to leave wakes it.  Readers that saw the claim meanwhile
        backed out and wait for l, so they are not starved by a writer that could not take the lock.
    */
    DLLLOCAL bool tryClaimWriteIntern(int tid) {
        if (write_tid.load(std::memory_order_relaxed) != -1) {
            return false;
        }
        // the writer's half of the handshake: claim, then check for readers (see tryReadFast())
        write_claim.store(true, std::memory_order_seq_cst);
        if (!readers.load(std::memory_order_seq_cst)) {
            write_tid.store(tid, std::memory_order_relaxed);
#ifdef DEBUG
            if (kind == QoreRWLockKind::Lvalue) {
                ++qore_lvalue_write_locks_held;
            }
#endif
            return true;
        }
        write_claim.store(false, std::memory_order_seq_cst);
        return false;
    }

    DLLLOCAL virtual void notifyIntern() {
    }

    //! Makes the counts of the lock current if no thread of this process has counted itself here since fork()
    /** Called with l held, before a thread counts itself or wakes a waiter; one load of a global in a process that has
        never forked.
    */
    DLLLOCAL void checkForkIntern() noexcept {
        if (qore_fork_vanished_generation && forkStale()) [[unlikely]] {
            repairForkIntern();
        }
    }

    //! Drops the waiters of threads that do not exist in this child of fork() (qore#10075)
    /** The thread that called fork() did not wait for the lock then, so with a stale stamp every counted waiter is one
        that does not exist, whatever the lock is for.  The conditions are initialized again: with such waiters, a
        signal or a broadcast can block or wake nobody, and their destruction waits for ever (glibc).
    */
    DLLLOCAL void dropVanishedWaitersIntern() noexcept {
        assert(forkStale());
        if (write_waiting.load(std::memory_order_relaxed)) {
            write_waiting.store(0, std::memory_order_relaxed);
            qore_condition_ops(write_cond).reinitAfterFork();
        }
        if (read_waiting) {
            read_waiting = 0;
            qore_condition_ops(read_cond).reinitAfterFork();
        }
    }

    //! Drops the waiters, and the read locks that the lock can tell, of threads that do not exist in this child
    /** Called with l held and a stale stamp.  A plain QoreVarRWLock (Var::rwl, QoreVarInfo::rwl) has no r-section and
        no thread holds a plain read lock across fork(), so every counted reader belonged to a vanished parent thread,
        also one that was counted for a moment beside a writer (see tryReadFast()) (qore#10067).  See QoreRWLockKind
        for the other locks.
    */
    DLLLOCAL virtual void repairForkIntern() noexcept {
        dropVanishedWaitersIntern();
        int cur_readers = kind != QoreRWLockKind::Public ? readers.load(std::memory_order_relaxed) : 0;
        if (cur_readers) {
            readers.fetch_sub(cur_readers, std::memory_order_seq_cst);
        }
        if (kind == QoreRWLockKind::InternalStriped) {
            write_tid.store(-1, std::memory_order_relaxed);
            write_claim.store(false, std::memory_order_seq_cst);
        }
        fork_gen.store(static_cast<uint16_t>(qore_fork_vanished_generation), std::memory_order_release);
    }

    qore_var_rwlock_priv(const qore_var_rwlock_priv&) = delete;
    qore_var_rwlock_priv& operator=(const qore_var_rwlock_priv&) = delete;
 };

class QoreAutoVarRWReadLocker {
public:
    //! creates the object and grabs the read lock
    DLLLOCAL QoreAutoVarRWReadLocker(QoreVarRWLock &n_l) : l(&n_l) {
        qore_var_rwlock_ops(l).rdlock();
    }

    //! creates the object and grabs the read lock
    DLLLOCAL QoreAutoVarRWReadLocker(QoreVarRWLock *n_l) : l(n_l) {
        qore_var_rwlock_ops(l).rdlock();
    }

    //! destroys the object and releases the lock
    DLLLOCAL ~QoreAutoVarRWReadLocker() {
        l->unlock();
    }

private:
    QoreAutoVarRWReadLocker(const QoreAutoVarRWReadLocker&) = delete;
    QoreAutoVarRWReadLocker& operator=(const QoreAutoVarRWReadLocker&) = delete;
    void *operator new(size_t) = delete;

protected:
    //! the pointer to the lock that will be managed
    QoreVarRWLock *l;
};

class QoreAutoVarRWWriteLocker {
public:
    //! creates the object and grabs the write lock
    DLLLOCAL QoreAutoVarRWWriteLocker(QoreVarRWLock &n_l) : l(&n_l) {
        qore_var_rwlock_ops(l).wrlock();
    }

    //! creates the object and grabs the write lock
    DLLLOCAL QoreAutoVarRWWriteLocker(QoreVarRWLock *n_l) : l(n_l) {
        qore_var_rwlock_ops(l).wrlock();
    }

    //! destroys the object and releases the lock
    DLLLOCAL ~QoreAutoVarRWWriteLocker() {
        l->unlock();
    }

protected:
    //! the pointer to the lock that will be managed
    QoreVarRWLock *l;

private:
    QoreAutoVarRWWriteLocker(const QoreAutoVarRWWriteLocker&) = delete;
    QoreAutoVarRWWriteLocker& operator=(const QoreAutoVarRWWriteLocker&) = delete;
    void *operator new(size_t) = delete;
};

class QoreSafeVarRWReadLocker {
public:
    //! creates the object and grabs the read lock
    DLLLOCAL QoreSafeVarRWReadLocker(QoreVarRWLock &n_l) : l(&n_l) {
        qore_var_rwlock_ops(l).rdlock();
        locked = true;
    }

    //! creates the object and grabs the read lock
    DLLLOCAL QoreSafeVarRWReadLocker(QoreVarRWLock *n_l) : l(n_l) {
        qore_var_rwlock_ops(l).rdlock();
        locked = true;
    }

    //! creates the object and grabs the read lock only if \a do_lock is true
    DLLLOCAL QoreSafeVarRWReadLocker(QoreVarRWLock& n_l, bool do_lock) : l(&n_l), locked(do_lock) {
        if (do_lock) {
            qore_var_rwlock_ops(l).rdlock();
        }
    }

    //! destroys the object and releases the lock
    DLLLOCAL ~QoreSafeVarRWReadLocker() {
        if (locked)
            l->unlock();
    }

    //! locks the object and updates the locked flag, assumes that the lock is not already held
    DLLLOCAL void lock() {
        assert(!locked);
        qore_var_rwlock_ops(l).rdlock();
        locked = true;
    }

    //! unlocks the object and updates the locked flag, assumes that the lock is held
    DLLLOCAL void unlock() {
        assert(locked);
        locked = false;
        l->unlock();
    }

    //! unlocks the object if the lock is held
    DLLLOCAL void release() {
        if (locked) {
            locked = false;
            l->unlock();
        }
    }

    //! will not unlock the lock when the destructor is run; do not use any other functions of this class after calling this function
    DLLLOCAL void stay_locked() {
        assert(locked);
        locked = false;
    }

protected:
    //! the pointer to the lock that will be managed
    QoreVarRWLock *l;

    //! lock flag
    bool locked;

private:
    QoreSafeVarRWReadLocker(const QoreSafeVarRWReadLocker&) = delete;
    QoreSafeVarRWReadLocker& operator=(const QoreSafeVarRWReadLocker&) = delete;
    void *operator new(size_t) = delete;
};

class QoreSafeVarRWWriteLocker {
private:
   //! this function is not implemented; it is here as a private function in order to prohibit it from being used
   DLLLOCAL QoreSafeVarRWWriteLocker(const QoreSafeVarRWWriteLocker&);

   //! this function is not implemented; it is here as a private function in order to prohibit it from being used
   DLLLOCAL QoreSafeVarRWWriteLocker& operator=(const QoreSafeVarRWWriteLocker&);

   //! this function is not implemented; it is here as a private function in order to prohibit it from being used
   DLLLOCAL void *operator new(size_t);

protected:
   //! the pointer to the lock that will be managed
   QoreVarRWLock *l;

   //! lock flag
   bool locked;

public:
   //! creates the object and grabs the write lock
   DLLLOCAL QoreSafeVarRWWriteLocker(QoreVarRWLock &n_l) : l(&n_l) {
      qore_var_rwlock_ops(l).wrlock();
      locked = true;
   }

   //! creates the object and grabs the write lock
   DLLLOCAL QoreSafeVarRWWriteLocker(QoreVarRWLock *n_l) : l(n_l) {
      qore_var_rwlock_ops(l).wrlock();
      locked = true;
   }

   //! creates the object and grabs the write lock only if \a do_lock is true
   DLLLOCAL QoreSafeVarRWWriteLocker(QoreVarRWLock& n_l, bool do_lock) : l(&n_l), locked(do_lock) {
      if (do_lock) {
         qore_var_rwlock_ops(l).wrlock();
      }
   }

   //! destroys the object and releases the lock
   DLLLOCAL ~QoreSafeVarRWWriteLocker() {
      if (locked)
         l->unlock();
   }

   //! locks the object and updates the locked flag, assumes that the lock is not already held
   DLLLOCAL void lock() {
      assert(!locked);
      qore_var_rwlock_ops(l).wrlock();
      locked = true;
   }

   //! unlocks the object and updates the locked flag, assumes that the lock is held
   DLLLOCAL void unlock() {
      assert(locked);
      locked = false;
      l->unlock();
   }

   //! unlocks the object if the lock is held
   DLLLOCAL void release() {
      if (locked) {
         locked = false;
         l->unlock();
      }
   }

   //! will not unlock the lock when the destructor is run; do not use any other functions of this class after calling this function
   DLLLOCAL void stay_locked() {
      assert(locked);
      locked = false;
   }
};

class QoreOptionalVarRWWriteLocker {
protected:
   QoreVarRWLock* l;

public:
   DLLLOCAL QoreOptionalVarRWWriteLocker(QoreVarRWLock* n_l) : l(qore_var_rwlock_ops(n_l).trywrlock() ? 0 : n_l) {
   }

   DLLLOCAL QoreOptionalVarRWWriteLocker(QoreVarRWLock& n_l) : l(qore_var_rwlock_ops(n_l).trywrlock() ? 0 : &n_l) {
   }

   DLLLOCAL ~QoreOptionalVarRWWriteLocker() {
      if (l)
         l->unlock();
   }

   DLLLOCAL operator bool() const {
      return (bool)l;
   }
};

class QoreOptionalVarRWReadLocker {
protected:
   QoreVarRWLock* l;

public:
   DLLLOCAL QoreOptionalVarRWReadLocker(QoreVarRWLock* n_l) : l(qore_var_rwlock_ops(n_l).tryrdlock() ? 0 : n_l) {
   }

   DLLLOCAL QoreOptionalVarRWReadLocker(QoreVarRWLock& n_l) : l(qore_var_rwlock_ops(n_l).tryrdlock() ? 0 : &n_l) {
   }

   DLLLOCAL ~QoreOptionalVarRWReadLocker() {
      if (l)
         l->unlock();
   }

   DLLLOCAL operator bool() const {
      return (bool)l;
   }
};

#endif
