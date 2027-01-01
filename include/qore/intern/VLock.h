/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    VLock.h

    Qore Programming Language

    Copyright (C) 2003 - 2023 David Nichols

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

#ifndef _QORE_VLOCK_H

#define _QORE_VLOCK_H

#include <qore/Qore.h>
#include <qore/AbstractSmartLock.h>

#include <vector>
#include <map>
#include <atomic>
#ifdef DEBUG
#include <cstring>
#endif

// see QoreForkHandlers.h
DLLLOCAL unsigned qore_fork_get_generation();

typedef std::map<int, class VLock*> vlock_map_t;

// testing shows that a vector is slightly faster than a deque for this usage
// and must faster than a list
typedef std::vector<AbstractSmartLock*> abstract_lock_list_t;

// forward references
class QoreCondition;

//! returned by VLock::condWait() when the wait ended because cancellation is to be delivered
#define QORE_VLOCK_WAIT_CANCELLED -1

// for tracking locks per thread and detecting deadlocks
class VLock : protected abstract_lock_list_t {
public:
    //! the constructor argument of unknownHolder()
    struct UnknownHolder {
    };

    DLLLOCAL VLock(int tid);
    DLLLOCAL explicit VLock(UnknownHolder);

    //! Returns the holder of a lock whose holding threads are not known, which never releases it
    /** It counts as vanished in every process; see qore_smart_lock_ops::renew()
    */
    DLLLOCAL static VLock* unknownHolder();

    DLLLOCAL ~VLock() {
        //printd(5, "VLock::~VLock() this=%p\n", this);
        purge();
        assert(begin() == end());
    }

    //! Adds a lock that the thread has taken; called only by the thread itself, as are pop() and find()
    DLLLOCAL void push(AbstractSmartLock* g);
    DLLLOCAL int pop(AbstractSmartLock* asl);
    DLLLOCAL AbstractSmartLock* find(AbstractSmartLock* g);

    //! Removes a lock that is deleted while the thread holds it; called with the lock's internal mutex held
    /** The list belongs to its thread, which can be changing it for another lock: a lock that another thread deletes is
        noted, and the thread removes it before it uses its list again.  No memory is allocated
    */
    DLLLOCAL void removeDeleted(AbstractSmartLock* g);

    // for blocking smart locks with deadlock detection
    DLLLOCAL int waitOn(AbstractSmartLock* asl, VLock* vl, ExceptionSink* xsink, int timeout_ms = 0);
    // for smart locks using an alternate condition variable
    DLLLOCAL int waitOn(AbstractSmartLock* asl, QoreCondition* cond, VLock* vl, ExceptionSink* xsink, int timeout_ms = 0);
    // for smart locks that can be held by more than one thread
    DLLLOCAL int waitOn(AbstractSmartLock* asl, vlock_map_t& vmap, ExceptionSink* xsink, int timeout_ms = 0);
    DLLLOCAL int getTID() const { return tid; }

    //! Returns true if the thread is one of a process that this one descends from (fork()): it does not exist here
    /** Unlike the TID, this also tells the signal thread of the parent from the one that the child starts with TID 0.
        The data of such a thread is never deleted (ThreadEntry::abandonAfterFork()), so the object can be read, but
        the thread can have been changing its list of locks
    */
    DLLLOCAL bool isVanished() const {
        return fork_generation != qore_fork_get_generation();
    }

    //! Returns true for unknownHolder()
    DLLLOCAL bool isUnknownHolder() const {
        return fork_generation == NoGeneration;
    }

    //! Makes the object one of a thread of this process; for the forking thread in a child process of fork()
    DLLLOCAL void renewAfterFork() {
        fork_generation = qore_fork_get_generation();
        // another thread of the parent can have been in removeDeleted()
        deleted_lck.reinitAfterFork();
        has_deleted.store(!deleted.empty(), std::memory_order_relaxed);
    }

    //! Raises the error of a lock that a thread that does not exist in this process holds
    /** Such a lock is never released: a wait for it would not end

        @param asl the lock that the current thread tries to take
        @param holder the thread that holds it

        @return -1
    */
    DLLLOCAL int raiseVanished(const AbstractSmartLock* asl, const VLock* holder, ExceptionSink* xsink) const;

    //! Waits on a condition variable with the given lock's internal mutex held
    /** If the thread's lock waits are cancellation points (see VLockCancellationPoint), a cancellation request or
        program interrupt wakes the wait at once (see QoreCondition::waitWithInterrupt()); otherwise this is a
        plain wait.

        A signal that wakes a thread whose wait then ends with a cancellation goes to another waiter of \a cond.

        @param cond the condition to wait on
        @param asl the lock whose internal mutex (\c asl_lock) is held by the caller
        @param timeout_ms the timeout in milliseconds; 0 means no timeout

        @return 0 if woken (the caller rechecks its state), \c ETIMEDOUT on timeout, or
        @ref QORE_VLOCK_WAIT_CANCELLED if cancellation is to be delivered; no exception is raised here, so that a
        caller that must first restore its state (a condition wait reacquiring its lock) can raise it afterwards
        with raiseCancel()
    */
    DLLLOCAL int condWait(QoreCondition& cond, AbstractSmartLock* asl, int64 timeout_ms);

    //! Raises the pending cancellation exception for the operation of the current cancellation point
    /** @return true if an exception was raised; false if no request is to be delivered any more (for example
        it was out of the thread's scope and has been dropped)
    */
    DLLLOCAL bool raiseCancel(ExceptionSink* xsink) const {
        return cancel_op && qore_check_cancel(xsink, cancel_op);
    }

    //! Returns the operation named in cancellation exceptions while lock waits are cancellation points, else nullptr
    DLLLOCAL const char* getCancelOperation() const {
        return cancel_op;
    }

    //! Sets the operation named in cancellation exceptions, making lock waits cancellation points; nullptr ends it
    DLLLOCAL void setCancelOperation(const char* op) {
        cancel_op = op;
    }

#ifdef DEBUG
    DLLLOCAL void show(class VLock* nvl) const;

    //! returns the number of locks that the list of the thread has
    DLLLOCAL size_t dbgSize() {
        purge();
        return size();
    }
#endif

private:
    //! no process has this generation: they are counted from 0
    static constexpr unsigned NoGeneration = ~0U;

    std::atomic<AbstractSmartLock*> waiting_on;   // the lock this object is waiting on
    int tid;
    //! the generation of the process that the thread belongs to; written only by the thread itself, before another
    //! thread can read it
    unsigned fork_generation = qore_fork_get_generation();
    //! while set, lock waits on this thread are cancellation points that name this operation; only the owning
    //! thread reads or writes it
    const char* cancel_op = nullptr;

    //! true if there are locks in \a deleted: all that a thread reads for each lock that it takes or releases
    std::atomic<bool> has_deleted{false};
    //! guards \a deleted; a leaf lock
    QoreThreadLock deleted_lck;
    //! the locks in the list that other threads have deleted; always has room for all locks that the list has room for
    abstract_lock_list_t deleted;
    //! the number of locks that both lists have room for
    size_t room = 0;

    //! Removes the locks that other threads have deleted from the list
    DLLLOCAL void purge() {
        if (has_deleted.load(std::memory_order_acquire)) [[unlikely]] {
            purgeIntern();
        }
    }

    DLLLOCAL void purgeIntern();

    //! waits for a lock: the shared part of the waitOn() variants
    DLLLOCAL int waitIntern(QoreCondition& cond, AbstractSmartLock* asl, ExceptionSink* xsink, int timeout_ms);

    // not implemented
    VLock(const VLock&);
    VLock& operator=(const VLock&);
};

//! Returns true if no thread of this process has used the condition; see qore_condition_ops::isStaleImpl()
DLLLOCAL bool qore_condition_is_stale(const QoreCondition* cond);

#ifdef DEBUG
//! debug builds only: the state of a lock or a queue as a thread that is changing it leaves it (see
//! dbg_call_while_internal_lock_held())
/** Every byte is overwritten, so that a process that reads the state instead of giving it up ends with a crash
*/
class DLLLOCAL QoreDbgHalfChanged {
public:
    //! saves the bytes and overwrites them; the overwritten numbers are positive
    DLLLOCAL void add(void* p, size_t size) {
        parts.push_back({p, std::vector<unsigned char>(static_cast<unsigned char*>(p),
            static_cast<unsigned char*>(p) + size)});
        memset(p, 0x5a, size);
    }

    //! writes the saved bytes back
    DLLLOCAL void restore() {
        for (auto i = parts.rbegin(), e = parts.rend(); i != e; ++i) {
            memcpy(i->p, i->old.data(), i->old.size());
        }
        parts.clear();
    }

private:
    struct DLLLOCAL Part {
        void* p;
        std::vector<unsigned char> old;
    };
    std::vector<Part> parts;
};
#endif

//! The library-internal operations of AbstractSmartLock
/** Called with the lock's internal mutex held if not stated otherwise
*/
class qore_smart_lock_ops {
public:
    DLLLOCAL explicit qore_smart_lock_ops(const AbstractSmartLock* l) : l(const_cast<AbstractSmartLock*>(l)) {
    }

    //! Makes the lock one of this process; called before each time that the lock's internal mutex is taken
    /** In a child process created with fork(), a thread of the parent that was inside the internal mutex at the moment
        of fork() does not exist, so the mutex would never be free.  The lock's own condition tells whether a thread of
        this process has used the lock before: no thread of this process can hold the mutex when none has.

        @see qore_smart_lock_guard, which is the only way to take the mutex
    */
    DLLLOCAL void enter() const {
        if (qore_condition_is_stale(&l->asl_cond)) [[unlikely]] {
            renew();
        }
    }

    //! Returns the number of threads of this process that wait for the lock; takes the lock's internal mutex
    DLLLOCAL int getWaiting() const;

    //! Returns the number of threads of this process that wait on the condition with the lock; takes the internal mutex
    DLLLOCAL int getConditionWaiting(QoreCondition* cond) const;

    //! The work of AbstractSmartLock::destructor(); a second call finds nothing left to do
    DLLLOCAL void destroy(ExceptionSink* xsink);

#ifdef DEBUG
    //! Releases the lock that the current thread holds and does the work of its destructor in one hold of the internal
    //! mutex, which this call takes: no thread that the release woke runs in between
    DLLLOCAL void dbgReleaseAndDestroy(ExceptionSink* xsink);

    //! Makes the lock look as if the thread that holds the internal mutex were changing it; see QoreDbgHalfChanged
    DLLLOCAL void dbgHalfChange(QoreDbgHalfChanged& state) const;
#endif

    //! Wakes the next waiting thread if the lock is free; called in the lock by a thread that gives up its wait
    /** The release of the lock can have woken this thread, whose wait then ended with an exception: no other thread
        would be woken.  The thread must not be counted as waiting any more
    */
    DLLLOCAL void passSignalOn();

    //! Returns true if the holder has the TID of the current thread, but is a thread that does not exist here
    /** Only the signal thread has the same TID (0) in each process
    */
    DLLLOCAL bool heldByVanishedNamesake(int mtid) const {
        return !mtid && !l->tid && l->vl->isVanished();
    }

private:
    AbstractSmartLock* l;

    //! The first use of the lock in a child process created with fork()
    /** The threads of the parent that waited for the lock, or on a condition with it, do not exist here: their counts
        are dropped.  If one of them was inside the internal mutex, then the mutex is initialized again, and what the
        thread was changing is taken as follows:
        - a holder other than that thread was not touched by it, and stays the holder: it is the thread that called
          fork(), or a thread that does not exist here (see VLock::isVanished());
        - if there is no such holder, then that thread was at most taking or releasing the lock, or deleting it: the data
          that the lock protects is not being changed, and the lock is free;
        - the readers of a read-write lock cannot be told, as their maps can be half changed: if there are any, the lock
          is held by VLock::unknownHolder() from then on
    */
    DLLLOCAL void renew() const;
};

//! Holds the internal mutex of a smart lock; the mutex is taken only in this way (see qore_smart_lock_ops::enter())
class qore_smart_lock_guard : public AutoLocker {
public:
    DLLLOCAL explicit qore_smart_lock_guard(const AbstractSmartLock* l) : AutoLocker(prepare(l)) {
    }

private:
    DLLLOCAL static QoreThreadLock* prepare(const AbstractSmartLock* l) {
        qore_smart_lock_ops(l).enter();
        return &l->asl_lock;
    }
};

//! Makes lock waits on the current thread cancellation points for the lifetime of the object
/** The Qore-level lock APIs (Mutex::lock(), RWLock::readLock(), Gate::enter(), Condition::wait(), ...) are
    cancellation points; the same smart locks are also used internally (for example for synchronized methods), where
    a wait must not end with a cancellation exception, so a wait only becomes a cancellation point inside the
    scope of this helper.  A cancellation request or program interrupt then wakes the wait at once.
*/
class VLockCancellationPoint {
public:
    DLLLOCAL VLockCancellationPoint(VLock* vl, const char* operation) : vl(vl), old_op(vl->getCancelOperation()) {
        assert(operation);
        vl->setCancelOperation(operation);
    }

    DLLLOCAL ~VLockCancellationPoint() {
        vl->setCancelOperation(old_op);
    }

private:
    VLock* vl;
    const char* old_op;

    VLockCancellationPoint(const VLockCancellationPoint&) = delete;
    VLockCancellationPoint& operator=(const VLockCancellationPoint&) = delete;
};

//! Suspends a VLockCancellationPoint for the lifetime of the object
/** Used where a wait must complete regardless of cancellation, such as a condition wait reacquiring its lock
    before it reports the cancellation.
*/
class VLockCancellationSuspend {
public:
    DLLLOCAL VLockCancellationSuspend(VLock* vl) : vl(vl), old_op(vl->getCancelOperation()) {
        vl->setCancelOperation(nullptr);
    }

    DLLLOCAL ~VLockCancellationSuspend() {
        vl->setCancelOperation(old_op);
    }

private:
    VLock* vl;
    const char* old_op;

    VLockCancellationSuspend(const VLockCancellationSuspend&) = delete;
    VLockCancellationSuspend& operator=(const VLockCancellationSuspend&) = delete;
};

#endif
