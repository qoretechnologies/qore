/*
  SmartMutex.cpp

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
#include <qore/SmartMutex.h>
#include "qore/intern/VLock.h"

#include <cassert>

SmartMutex::~SmartMutex() {
    assert(cmap.empty());
}

int SmartMutex::releaseImpl() {
    if (tid < 0) {
        return -1;
    }
    return 0;
}

int SmartMutex::grabImpl(int mtid, VLock *nvl, ExceptionSink *xsink, int64 timeout_ms) {
    if (tid == mtid && !qore_smart_lock_ops(this).heldByVanishedNamesake(mtid)) {
        // getName() for possible inheritance
        xsink->raiseException("LOCK-ERROR", "TID %d called %s::lock() twice without an intervening %s::unlock()", tid, getName(), getName());
        return -1;
    }
    // a wait that ends with the lock still held waits again only for the rest of the timeout
    QoreWaitDeadline deadline(timeout_ms);
    while (tid >= 0) {
        int64 wait_ms = timeout_ms;
        if (deadline.active() && !(wait_ms = deadline.remainingMs())) {
            return -1;
        }
        qore_smart_lock_ops(this).dropVanishedWaiters();
        waiting++;
        int rc =  nvl->waitOn((AbstractSmartLock *)this, vl, xsink, wait_ms);
        waiting--;
        if (rc) {
            return -1;
        }
    }
    if (tid == Lock_Deleted) {
        // getName() for possible inheritance
        xsink->raiseException("LOCK-ERROR", "%s has been deleted in another thread", getName());
        return -1;
    }
    return 0;
}

int SmartMutex::releaseImpl(ExceptionSink *xsink) {
    int mtid = q_gettid();
    if (tid < 0) {
        // getName() for possible inheritance
        xsink->raiseException("LOCK-ERROR", "TID %d called %s::unlock() while the lock was already unlocked", mtid, getName());
        return -1;
    }
    if (tid != mtid || qore_smart_lock_ops(this).heldByVanishedNamesake(mtid)) {
        // getName() for possible inheritance
        xsink->raiseException("LOCK-ERROR", "TID %d called %s::unlock() while the lock is held by tid %d", mtid, getName(), tid);
        return -1;
    }
    return 0;
}

int SmartMutex::tryGrabImpl(int mtid, VLock *nvl) {
    if (tid != Lock_Unlocked) {
        return -1;
    }
    return 0;
}

int SmartMutex::externWaitImpl(int mtid, QoreCondition *cond, ExceptionSink *xsink, int64 timeout_ms) {
    // make sure this TID owns the lock
    if (verify_wait_unlocked(mtid, xsink)) {
        return -1;
    }

    qore_smart_lock_ops(this).dropVanishedWaiters();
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
    // signals fired at any point after this (during release, before wait,
    // during wait, or during lock reacquisition in grabImpl)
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

void SmartMutex::destructorImpl(ExceptionSink *xsink) {
    qore_smart_lock_ops(this).dropVanishedWaiters();
    cond_map_t::iterator i = cmap.begin(), e = cmap.end();
    if (i != e) {
        xsink->raiseException("LOCK-ERROR", "%s object deleted in TID %d while one or more Condition variables were "
            "waiting on it", getName(), q_gettid());
        // wake up all condition variables waiting on this mutex
        for (; i != e; i++) {
            i->first->broadcast();
        }
    }
}

bool SmartMutex::owns_lock() {
    AutoLocker al(&asl_lock);
    return tid == q_gettid() ? true : false;
}
