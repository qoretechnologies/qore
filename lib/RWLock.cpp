/*
    RWLock.cpp

    Read-Write Lock object (default: prefer readers to allow recursively grabbing the read lock)
    prefer writers not yet tested/completely implemented (ex: should throw an exception if a
    thread holding the read lock tries to recursively grab the read lock)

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
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/VLock.h"
#include "qore/RWLock.h"

#include <cassert>
#include <new>

RWLock::RWLock(bool p) : readRequests(0), prefer_writers(p), num_readers(0) {
}

RWLock::~RWLock() {
    assert(tmap.empty());
    assert(cmap.empty());
}

void qore_rwlock_intern_ops::renewState(bool whole) {
    b->readRequests = 0;
    if (whole) {
        return;
    }
    // the old maps can be half changed: they are given up without being read
    new (&b->tmap) tid_map_t();
    new (&b->vmap) vlock_map_t();
    // each reader counts, and the thread that was inside the mutex changed only its own count
    if (b->num_readers) {
        b->num_readers = 0;
        if (b->tid != RWLock::Lock_Deleted) {
            b->vl = VLock::unknownHolder();
            b->tid = b->vl->getTID();
        }
    }
}

#ifdef DEBUG
void qore_rwlock_intern_ops::dbgHalfChange(QoreDbgHalfChanged& state) const {
    state.add(&b->tmap, sizeof b->tmap);
    state.add(&b->vmap, sizeof b->vmap);
    state.add(&b->readRequests, sizeof b->readRequests);
}
#endif

bool qore_rwlock_intern_ops::holdersUnknown() const {
    return b->tid >= 0 && b->vl->isUnknownHolder();
}

bool qore_rwlock_intern_ops::checkHoldersUnknown(ExceptionSink* xsink) const {
    if (!holdersUnknown()) [[likely]] {
        return false;
    }
    getVLock()->raiseVanished(b, b->vl, xsink);
    return true;
}

bool RWLock::lockOwner() const {
    int mtid = q_gettid();
    qore_smart_lock_guard al(this);
    return (tid == mtid && !qore_smart_lock_ops(this).heldByVanishedNamesake(mtid))
        || (readLockOwnerIntern(mtid) && !qore_rwlock_intern_ops(this).getVanishedNamesake(mtid));
}

bool RWLock::writeLockOwner() const {
    int mtid = q_gettid();
    qore_smart_lock_guard al(this);
    return tid == mtid && !qore_smart_lock_ops(this).heldByVanishedNamesake(mtid);
}

bool RWLock::readLockOwner() const {
    int mtid = q_gettid();
    qore_smart_lock_guard al(this);
    return readLockOwnerIntern(mtid) && !qore_rwlock_intern_ops(this).getVanishedNamesake(mtid);
}

int qore_rwlock_intern_ops::getWaiting(bool readers) const {
    qore_smart_lock_guard al(b);
    return readers ? b->readRequests : b->waiting;
}

const VLock* qore_rwlock_intern_ops::getVanishedNamesake(int mtid) const {
    if (mtid) [[likely]] {
        return nullptr;
    }
    vlock_map_t::const_iterator i = b->vmap.find(mtid);
    return i != b->vmap.end() && i->second->isVanished() ? i->second : nullptr;
}

int RWLock::numReaders() {
    return num_readers;
}

int RWLock::externWaitImpl(int mtid, QoreCondition *cond, ExceptionSink *xsink, int64 timeout_ms) {
    if (qore_rwlock_intern_ops(this).checkHoldersUnknown(xsink)) {
        return -1;
    }
    // make sure this TID owns the lock
    if (mtid == tid && !qore_smart_lock_ops(this).heldByVanishedNamesake(mtid)) { // in write lock
        // insert into cond map
        cond_map_t::iterator i = cmap.find(cond);
        if (i == cmap.end()) {
            i = cmap.insert(std::make_pair(cond, 1)).first;
        } else {
            ++(i->second);
        }

        // save vlock
        VLock *nvl = vl;

        // record signal generation before releasing the lock so we can detect
        // signals fired at any point after this
        uint64_t gen = cond->getSignalGen();

        // release lock
        release_intern();

        int rc;
        // check if a signal/broadcast was already fired before we start waiting
        if (cond->getSignalGen() != gen) {
            rc = 0;
        } else {
            // wait for condition
            // a cancellation point if the caller made it one; see VLock::condWait()
            rc = nvl->condWait(*cond, this, timeout_ms > 0 ? timeout_ms : 0);
        }

        // check for signals before reacquiring the lock for efficiency
        if (rc == ETIMEDOUT && cond->getSignalGen() != gen) {
            rc = 0;
        }

        // reacquire the lock BEFORE erasing from the cond map, so we can safely
        // check the signal generation after reacquisition.  During grabImpl, this
        // thread waits on asl_cond (not the user's condition), so any broadcast on
        // the user's condition during that window would be lost without this check.
        // the lock is always reacquired before the wait returns, including when it reports a cancellation
        int grab_rc;
        {
            VLockCancellationSuspend no_cancel(nvl);
            grab_rc = grabImpl(mtid, nvl, xsink);
        }
        if (grab_rc) {
            // error: clean up cond map before returning
            if (!--(i->second)) {
                cmap.erase(i);
            }
            return -1;
        }

        grab_intern(mtid, nvl);

        // detect signals/broadcasts that were fired at any point during this wait
        // cycle: during pthread_cond_wait/timedwait, OR during the grabImpl window
        // when the thread was on asl_cond instead of the user's condition.
        // The cond is still in the cmap, so it is safe to dereference.
        if (rc == ETIMEDOUT && cond->getSignalGen() != gen) {
            rc = 0;
        }

        // now erase from cond map
        if (!--(i->second)) {
            cmap.erase(i);
        }

        if (rc == QORE_VLOCK_WAIT_CANCELLED) {
            // raised with the lock held again; a request that is no longer to be delivered is a wakeup
            return nvl->raiseCancel(xsink) ? -1 : 0;
        }
        return rc;
    }

    if (tid == Lock_Deleted) {
        xsink->raiseException("LOCK-ERROR", "TID %d trying to wait on %s object, but it has been deleted in " \
            "another thread", mtid, getName());
        return -1;
    }

    tid_map_t::iterator i = tmap.find(mtid);
    if (i == tmap.end() || qore_rwlock_intern_ops(this).getVanishedNamesake(mtid)) {
        xsink->raiseException("LOCK-ERROR", "TID %d trying to wait on %s object while not holding either the read " \
            "or write lock", mtid, getName());
        return -1;
    }
    // issue #2817: handle the case when the read lock is held recursively
    int read_count = i->second;

    // in read lock
    // insert into cond map
    cond_map_t::iterator ci = cmap.find(cond);
    if (ci == cmap.end()) {
        ci = cmap.insert(std::make_pair(cond, 1)).first;
    } else {
        ++(ci->second);
    }

    // save vlock
    VLock *nvl = vmap[mtid];

    // record signal generation before releasing the lock so we can detect
    // signals fired at any point after this
    uint64_t gen = cond->getSignalGen();

    // release lock
    // issue #2817: handle the case when the read lock is held recursively
    for (int j = 0; j < read_count; ++j) {
        qore_rwlock_intern_ops(this).release_read_lock_intern(i);
    }

    int rc;
    // check if a signal/broadcast was already fired before we start waiting
    if (cond->getSignalGen() != gen) {
        rc = 0;
    } else {
        // wait for condition
        // a cancellation point if the caller made it one; see VLock::condWait()
        rc = nvl->condWait(*cond, this, timeout_ms > 0 ? timeout_ms : 0);
    }

    // check for signals before reacquiring the lock for efficiency
    if (rc == ETIMEDOUT && cond->getSignalGen() != gen) {
        rc = 0;
    }

    // reacquire the lock BEFORE erasing from the cond map, so we can safely
    // check the signal generation after reacquisition.  During grab_read_lock_intern,
    // this thread may wait on the read condition (not the user's condition), so any
    // broadcast on the user's condition during that window would be lost without
    // this check.
    // issue #2817: handle the case when the read lock is held recursively
    // the lock is always reacquired before the wait returns, including when it reports a cancellation
    {
        VLockCancellationSuspend no_cancel(nvl);
        for (int j = 0; j < read_count; ++j) {
            if (qore_rwlock_intern_ops(this).grab_read_lock_intern(mtid, nvl, 0, xsink)) {
                // error: clean up cond map before returning
                if (!--(ci->second)) {
                    cmap.erase(ci);
                }
                return -1;
            }
        }
    }

    // detect signals/broadcasts that were fired at any point during this wait
    // cycle: during pthread_cond_wait/timedwait, OR during the lock reacquisition
    // window when the thread was on a different condition variable.
    // The cond is still in the cmap, so it is safe to dereference.
    if (rc == ETIMEDOUT && cond->getSignalGen() != gen) {
        rc = 0;
    }

    // now erase from cond map
    if (!--(ci->second)) {
        cmap.erase(ci);
    }

    if (rc == QORE_VLOCK_WAIT_CANCELLED) {
        // raised with the lock held again; a request that is no longer to be delivered is a wakeup
        return nvl->raiseCancel(xsink) ? -1 : 0;
    }
    return rc;
}

int RWLock::grabImpl(int mtid, VLock *nvl, ExceptionSink *xsink, int64 timeout_ms) {
    // check for errors
    if (tid == mtid && !qore_smart_lock_ops(this).heldByVanishedNamesake(mtid)) {
        xsink->raiseException("LOCK-ERROR", "TID %d tried to grab the write lock twice", tid);
        return -1;
    }
    // check if this thread holds a read lock - upgrading from read to write lock would deadlock
    if (tmap.find(mtid) != tmap.end() && !qore_rwlock_intern_ops(this).getVanishedNamesake(mtid)) {
        xsink->raiseException("LOCK-ERROR", "TID %d tried to acquire the write lock while holding the read lock; "
            "read-to-write lock upgrades are not supported and would result in a deadlock", mtid);
        return -1;
    }
    // a wait that ends with the lock still held waits again only for the rest of the timeout
    QoreWaitDeadline deadline(timeout_ms);
    while (tid >= 0 || (tid == Lock_Unlocked && num_readers)) {
        int64 wait_ms = timeout_ms;
        if (deadline.active() && !(wait_ms = deadline.remainingMs())) {
            // a release can have woken this thread, and readers have the lock now: others can wait for the same
            qore_smart_lock_ops(this).passSignalOn();
            return -1;
        }
        ++waiting;
        int rc;
        // if the write lock is grabbed, send vl (only one thread owns the lock)
        if (tid >= 0)
            rc = nvl->waitOn((AbstractSmartLock *)this, vl, xsink, wait_ms);
        else  // otherwise the read lock is grabbed, so send vmap (many threads own the lock)
            rc = nvl->waitOn((AbstractSmartLock *)this, vmap, xsink, wait_ms);
        --waiting;
        if (rc) {
            qore_smart_lock_ops(this).passSignalOn();
            return -1;
        }
    }
    if (tid == Lock_Deleted) {
        xsink->raiseException("LOCK-ERROR", "The %s object has been deleted in another thread", getName());
        return -1;
    }
    return 0;
}

void RWLock::signalAllImpl() {
    if (waiting)
        asl_cond.broadcast();
    if (readRequests)
        read.broadcast();
}

void RWLock::signalImpl() {
    if (prefer_writers) {
        if (waiting)
            asl_cond.signal();
        else if (readRequests)
            read.broadcast();
    } else {
        if (readRequests)
            read.broadcast();
        else if (waiting)
            asl_cond.signal();
    }
}

void RWLock::destructorImpl(ExceptionSink *xsink) {
    cond_map_t::iterator i = cmap.begin(), e = cmap.end();
    if (i != e) {
        xsink->raiseException("RWLOCK-ERROR", "%s object deleted in TID %d while one or more Condition variables " \
            "were waiting on it", getName(), q_gettid());
        // wake up all condition variables waiting on this mutex
        for (; i != e; i++)
            i->first->broadcast();
    }

    num_readers = 0;

    // release all read locks, but do not remove from the thread resource list
    for (vlock_map_t::iterator vi = vmap.begin(), ve = vmap.end(); vi != ve; ++vi) {
        vi->second->removeDeleted(this);
    }

    vmap.clear();
    tmap.clear();
}

// return value 0 = last read lock for this thread released
int qore_rwlock_intern_ops::cleanup_read_lock_internImpl(RWLock* b, tid_map_t::iterator i) {
    if (!--(i->second)) {
        vlock_map_t::iterator vi = b->vmap.find(i->first);
        // pop the lock from this thread's lock list
        vi->second->pop((AbstractSmartLock *)b);
        // do not remove from the thread resource list here
        // remove map entries for this thread
        b->tmap.erase(i);
        b->vmap.erase(vi);
        assert((!b->tmap.empty() && b->num_readers) || (b->tmap.empty() && !b->num_readers));
        return 0;
    }
    return -1;
}

// internal use only - releases read and write locks
int RWLock::releaseImpl() {
    if (num_readers) {
        // signal writers if any are waiting
        if (!--num_readers && waiting) {
            asl_cond.signal();
        }

        int mtid = q_gettid();
        // remove reader for this thread
        tid_map_t::iterator ti = tmap.find(mtid);
        assert(ti != tmap.end());

        qore_rwlock_intern_ops(this).cleanup_read_lock_intern(ti);
        return -1;
    } else if (tid >= 0 && !qore_rwlock_intern_ops(this).holdersUnknown()) {
        return 0;
    }
    return -1;
}

// thread exited holding the lock: remove whatever lock was locked
int RWLock::cleanupImpl() {
    if (qore_rwlock_intern_ops(this).holdersUnknown() || (tid < 0 && !num_readers)) [[unlikely]] {
        // the thread can hold the read lock, which its own list of locks tells, also after the lock was deleted: a
        // deletion with unknown holders removes it from no list; the lock stays as it is
        VLock* nvl = getVLock();
        if (nvl->find(this)) {
            nvl->pop(this);
        }
        return 0;
    }
    int rc = 0;
    // if it was a read lock
    if (num_readers) {
        int mtid = q_gettid();
        // remove reader for this thread
        vlock_map_t::iterator vi = vmap.find(mtid);

        // vmap entry must be present for this thread
        assert(vi != vmap.end());

        // delete entry from the thread lock list
        vi->second->pop(this);
        // erase vlock map entry
        vmap.erase(vi);
        tid_map_t::iterator ti = tmap.find(mtid);

        // tmap entry must be present if we found a vmap entry
        assert(ti != tmap.end());

        // subtract number of times this thread held the read lock from num_readers
        num_readers -= ti->second;
        // wake up threads waiting on write lock, if any
        if (!num_readers && waiting) {
            asl_cond.signal();
        }

        // erase thread map entry
        tmap.erase(ti);
        assert((!tmap.empty() && num_readers) || (tmap.empty() && !num_readers));
        rc = -1;
    } else if (tid >= 0) { // if it was the write lock
        // this thread must own the lock
        assert(tid == q_gettid());
        // mark the lock as unlocked, remove it from the thread's lock list, and wake up sleeping thread(s)
        release_and_signal();

        rc = -1;
    }

    return rc;
}

int RWLock::releaseImpl(ExceptionSink *xsink) {
    int mtid = q_gettid();
    if (qore_rwlock_intern_ops(this).checkHoldersUnknown(xsink)) {
        return -1;
    }
    if (tid == Lock_Deleted) {
        xsink->raiseException("LOCK-ERROR", "The %s object has been deleted in another thread", getName());
        return -1;
    }
    if (tid == Lock_Unlocked) {
        xsink->raiseException("LOCK-ERROR", "TID %d called %s::writeUnlock() while not holding the write lock", mtid,
            getName());
        return -1;
    }
    if (tid != mtid || qore_smart_lock_ops(this).heldByVanishedNamesake(mtid)) {
        // use getName() here so it can be safely inherited
        xsink->raiseException("LOCK-ERROR", "%s::writeUnlock() called by TID %d while the write lock is held by " \
            "TID %d", getName(), mtid, tid);
        return -1;
    }
    return 0;
}

int RWLock::tryGrabImpl(int mtid, class VLock *nvl) {
    if (tid != Lock_Unlocked || num_readers)
        return -1;

    return 0;
}

void qore_rwlock_intern_ops::set_initial_read_lock_internImpl(RWLock* b, int mtid, VLock *nvl) {
    // only set these values the first time the lock is acquired
    b->tmap[mtid] = 1;
    b->vmap[mtid] = nvl;
    // now register that we have grabbed this lock with the thread list
    nvl->push((AbstractSmartLock *)b);
    // register the thread resource
    set_thread_resource((AbstractThreadResource *)b);
}

void qore_rwlock_intern_ops::mark_read_lock_internImpl(RWLock* b, int mtid, VLock *nvl) {
    ++b->num_readers;

    // add read lock to thread and vlock maps
    // (do not set vl, set in vmap instead)
    tid_map_t::iterator i = b->tmap.find(mtid);
    if (i == b->tmap.end())
        qore_rwlock_intern_ops(b).set_initial_read_lock_intern(mtid, nvl);
    else // increment lock count otherwise
        ++(i->second);
}

int RWLock::readLock(ExceptionSink *xsink, int64 timeout_ms) {
    int mtid = q_gettid();
    VLock *nvl = getVLock();
    qore_smart_lock_guard al(this);

    if (tid == mtid && !qore_smart_lock_ops(this).heldByVanishedNamesake(mtid)) {
        xsink->raiseException("LOCK-ERROR", "TID %d called %s::readLock() while holding the write lock", mtid,
            getName());
        return -1;
    }

    return qore_rwlock_intern_ops(this).grab_read_lock_intern(mtid, nvl, timeout_ms, xsink);
}

// assumes the write lock is not grabbed by this thread
int qore_rwlock_intern_ops::grab_read_lock_internImpl(RWLock* b, int mtid, VLock *nvl, int64 timeout_ms, ExceptionSink *xsink) {
    if (b->tid >= 0) {
        // a wait that ends with the write lock still held waits again only for the rest of the timeout
        QoreWaitDeadline deadline(timeout_ms);
        do {
            int64 wait_ms = timeout_ms;
            if (deadline.active() && !(wait_ms = deadline.remainingMs())) {
                return -1;
            }
            ++b->readRequests;
            int rc;
            rc = nvl->waitOn((AbstractSmartLock *)b, &b->read, b->vl, xsink, wait_ms);
            --b->readRequests;
            if (rc) {
                qore_smart_lock_ops(b).passSignalOn();
                return -1;
            }
        } while (b->tid >= 0);

        if (b->tid == b->Lock_Deleted) {
            xsink->raiseException("LOCK-ERROR", "The %s object has been deleted in another thread", b->getName());
            return -1;
        }
        ++b->num_readers;

        // we know that this thread was not in the read lock because the write lock was grabbed before
        qore_rwlock_intern_ops(b).set_initial_read_lock_intern(mtid, nvl);
        return 0;
    }

    if (b->tid == b->Lock_Deleted) {
        xsink->raiseException("LOCK-ERROR", "The %s object has been deleted in another thread", b->getName());
        return -1;
    }

    // this thread would count itself with the holds of the other thread, and release them
    if (const VLock* holder = qore_rwlock_intern_ops(b).getVanishedNamesake(mtid)) [[unlikely]] {
        return nvl->raiseVanished(b, holder, xsink);
    }

    // read lock must be open
    qore_rwlock_intern_ops(b).mark_read_lock_intern(mtid, nvl);

    return 0;
}

void qore_rwlock_intern_ops::release_read_lock_internImpl(RWLock* b, tid_map_t::iterator i) {
    // signal writers if any are waiting
    if (!--b->num_readers && b->waiting) {
        b->asl_cond.signal();
    }

    // if this thread has released it's last read lock, then remove the thread resource
    if (!qore_rwlock_intern_ops(b).cleanup_read_lock_intern(i))
        remove_thread_resource((AbstractThreadResource *)b);
}

int RWLock::readUnlock(ExceptionSink* xsink) {
    int mtid = q_gettid();
    qore_smart_lock_guard al(this);
    if (qore_rwlock_intern_ops(this).checkHoldersUnknown(xsink)) {
        return -1;
    }
    if (tid == mtid && !qore_smart_lock_ops(this).heldByVanishedNamesake(mtid)) {
        xsink->raiseException("LOCK-ERROR", "TID %d called %s::readUnlock() while holding the write lock", mtid,
            getName());
        return -1;
    }

    if (tid == Lock_Deleted) {
        xsink->raiseException("LOCK-ERROR", "The %s object has been deleted in another thread", getName());
        return -1;
    }

    tid_map_t::iterator i = tmap.find(mtid);
    if (i == tmap.end() || qore_rwlock_intern_ops(this).getVanishedNamesake(mtid)) {
        xsink->raiseException("LOCK-ERROR", "TID %d called %s::readUnlock() while not holding the read lock", mtid,
            getName());
        return -1;
    }

    qore_rwlock_intern_ops(this).release_read_lock_intern(i);
    return 0;
}

int RWLock::tryReadLock() {
    qore_smart_lock_guard al(this);
    if (tid != Lock_Unlocked || qore_rwlock_intern_ops(this).getVanishedNamesake(q_gettid())) {
        return -1;
    }

    qore_rwlock_intern_ops(this).mark_read_lock_intern(q_gettid(), getVLock());

    return 0;
}
