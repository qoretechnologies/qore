/*
    QoreRWLock.cpp

    Read-Write Lock objects; readers are always preferred, which is what allows the read lock to be
    grabbed recursively.  Preferring writers is not implemented: a thread holding the read lock
    that grabs it again would deadlock behind a queued writer.

    Qore Programming Language

    Copyright (C) 2003 - 2026 David Nichols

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
#include "qore/intern/qore_var_rwlock_priv.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreProgramObjectLockOps.h"

QoreRWLock::QoreRWLock() : priv(new qore_var_rwlock_priv) {
    // not the lock of an lvalue
    priv->kind = QoreRWLockKind::Public;
}

QoreRWLock::~QoreRWLock() {
    delete priv;
}

void qore_rwlock_ops::reinitAfterForkImpl(QoreRWLock* b) {
    b->priv->reinitAfterFork();
}

void qore_rwlock_ops::setInternalImpl(QoreRWLock* b, bool striped) {
    b->priv->kind = striped ? QoreRWLockKind::InternalStriped : QoreRWLockKind::Internal;
}

bool qore_rwlock_ops::writeLockedByVanishedThreadImpl(const QoreRWLock* b) {
    return b->priv->writeLockedByVanishedThread();
}

#ifdef DEBUG
qore_var_rwlock_priv* qore_rwlock_ops::dbgPriv() const {
    return b->priv;
}
#endif

int QoreRWLock::wrlock() {
    priv->wrlock();
    return 0;
}

int QoreRWLock::trywrlock() {
    return priv->trywrlock();
}

int QoreRWLock::unlock() {
    priv->unlock();
    return 0;
}

int QoreRWLock::rdlock() {
    priv->rdlock();
    return 0;
}

int QoreRWLock::tryrdlock() {
    return priv->tryrdlock();
}

QoreVarRWLock::QoreVarRWLock(qore_var_rwlock_priv* p) : priv(p) {
}

QoreVarRWLock::QoreVarRWLock() : priv(new qore_var_rwlock_priv) {
}

//! destroys the lock
QoreVarRWLock::~QoreVarRWLock() {
    delete priv;
}

#ifdef DEBUG
thread_local constinit int qore_lvalue_write_locks_held = 0;
thread_local constinit int qore_lvalue_nested_locks = 0;
thread_local constinit void (*qore_var_rwlock_wait_hook)(qore_var_rwlock_priv*) = nullptr;

//! called before the thread waits for the lock of an lvalue
static void check_lvalue_lock() {
    // the lock of a variable or an object is never taken while the lock of the changes through weak references is
    // held: the lvalue helper releases it first (qore#9641)
    assert(!qore_thread_holds_weak_write());
    if (qore_lvalue_write_locks_held) {
        ++qore_lvalue_nested_locks;
    }
}
#endif

//! grabs the write lock
void qore_var_rwlock_ops::wrlockImpl(QoreVarRWLock* b) {
#ifdef DEBUG
    check_lvalue_lock();
#endif
    b->priv->wrlock();
}

//! tries to grab the write lock; does not block if unsuccessful; returns 0 if successful
int qore_var_rwlock_ops::trywrlockImpl(QoreVarRWLock* b) {
    return b->priv->trywrlock();
}

#ifdef DEBUG
bool qore_var_rwlock_ops::writeLockedByCurrentThreadImpl(const QoreVarRWLock* b) {
    return b->priv->write_tid.load(std::memory_order_relaxed) == q_gettid();
}
#endif

//! unlocks the lock (assumes the lock is locked)
void QoreVarRWLock::unlock() {
    priv->unlock();
}

//! grabs the read lock
void qore_var_rwlock_ops::rdlockImpl(QoreVarRWLock* b) {
#ifdef DEBUG
    check_lvalue_lock();
#endif
    b->priv->rdlock();
}

//! tries to grab the read lock; does not block if unsuccessful; returns 0 if successful
int qore_var_rwlock_ops::tryrdlockImpl(QoreVarRWLock* b) {
    return b->priv->tryrdlock();
}
