/*
    VLock.cpp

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
#include <qore/AutoVLock.h>
#include <qore/intern/QoreLibIntern.h>
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/VLock.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreMiscMembersOps.h"
#endif

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <iterator>
#include <limits>
#include <new>
#include <string>
#include <vector>

struct qore_obj_notification_s {
    //! held with a weak reference from the time that the write is noted until all the notifications have run
    /** The weak reference keeps the object, its class and its Program allocated, not the object alive: a strong one
        would make its release decide on the collection of the object's recursive set, for each object of the path of
        each write, in addition to the release that ends the call of the notification (qore#9791).

        Those noted before a lock handoff are held with a strong reference as well (see LValueLockHandoffHelper)
    */
    QoreObject* obj;
    std::string member;

    DLLLOCAL qore_obj_notification_s(QoreObject* o, const char* m) : obj(o), member(m) {}
};

typedef std::vector<qore_obj_notification_s> qore_notify_list_t;

struct qore_avl_private {
    qore_notify_list_t *notify_list;
    //! the notifications that were noted before a lock handoff: a store that is made again does not note them again;
    //! their receivers are held with a strong reference as well
    size_t handed_off = 0;
    //! the notifications dropped for a store that is made again; they are not run, and their weak references are
    //! released with the others, after the lock: the last one frees the object with the lock that is held
    qore_notify_list_t dropped;
    //! the records of the writes of members of objects watched by data breakpoints that the lvalue made, for the other
    //! Programs, made when the lock is released, after the values are stored (qore#5565); their objects are compared
    //! by address only, never dereferenced
    std::vector<DataWatchPendingNote>* data_watch_notes = nullptr;

    DLLLOCAL void addDataWatchNote(const DataWatchPendingNote& note) {
        if (!data_watch_notes) {
            data_watch_notes = new std::vector<DataWatchPendingNote>;
        } else {
            for (const DataWatchPendingNote& n : *data_watch_notes) {
                if (n.obj == note.obj && n.pgm == note.pgm) {
                    return;
                }
            }
        }
        data_watch_notes->push_back(note);
    }

    DLLLOCAL qore_avl_private() : notify_list(0) {
    }

    DLLLOCAL ~qore_avl_private() {
        if (notify_list)
            delete notify_list;
        delete data_watch_notes;
    }

    DLLLOCAL void add(QoreObject* obj, const char* mem) {
        //printd(5, "qore_avl_private::add(%p, '%s')\n", obj, mem);
        if (!notify_list) {
            notify_list = new qore_notify_list_t;
        } else {
            // each member that the write passes through or changes is reported once for each object, in the order of
            // the path (qore#10105)
            for (const qore_obj_notification_s& n : *notify_list) {
                if (n.obj == obj && n.member == mem) {
                    return;
                }
            }
        }

        notify_list->push_back(qore_obj_notification_s(obj, mem));
        // the caller holds the object, which it has just written: once the lock is released, a notification of another
        // receiver or another thread can release the last reference to it and destroy it; it is not notified then (see
        // qore_object_ops::execMemberNotification()).  A native callback of the operation itself does not destroy it
        // (see LValueLockHandoffHelper)
        obj->tRef();
    }

    //! drops the notifications noted since the last lock handoff; releases nothing, as the lock is held
    DLLLOCAL void drop() {
        if (!notify_list || notify_list->size() == handed_off) {
            return;
        }
        // the usual case allocates nothing
        if (!handed_off && dropped.empty()) {
            dropped.swap(*notify_list);
            return;
        }
        dropped.insert(dropped.end(), notify_list->begin() + handed_off, notify_list->end());
        notify_list->erase(notify_list->begin() + handed_off, notify_list->end());
    }
};

// AutoVLock owns notifications separately from its lock. Keep those for the original operation's scope while
// the old parent lvalue is finalized; running them now would expose the object before the operation changed it.
class LValueLockHandoffHelper {
public:
    DLLLOCAL explicit LValueLockHandoffHelper(AutoVLock& lock) : lock(lock), notifications(lock.priv) {
        if (notifications && notifications->notify_list) {
            // the native callback that follows can release the last reference to a receiver before the operation that
            // the notification reports has been made: the receiver is kept alive, so that it is still notified
            // (qore#6010); only this path pays for it
            const qore_notify_list_t& list = *notifications->notify_list;
            for (size_t i = notifications->handed_off, e = list.size(); i < e; ++i) {
                list[i].obj->refSelf();
            }
            notifications->handed_off = list.size();
        }
        lock.priv = nullptr;
    }

    DLLLOCAL ~LValueLockHandoffHelper() {
        assert(!lock.priv);
        lock.priv = notifications;
    }

private:
    AutoVLock& lock;
    qore_avl_private* notifications;
};

void LValueHelper::finishForCallback() {
    ExceptionSink* xsink = vl.xsink;
    LValueLockHandoffHelper notifications(vl);
    disableMemberWriteBack();
    // Use the complete finalization sequence, including future state added to this helper. Reconstructing the
    // same non-overlapping object also replaces its AutoVLock subobject; the saved reference denotes that new member.
    // The empty constructor allocates nothing. No extra field or branch is needed on ordinary lvalue paths.
    this->~LValueHelper();
    new (this) LValueHelper(xsink);
}

AutoVLock::AutoVLock(ExceptionSink* n_xsink) : o(0), xsink(n_xsink), priv(0) {
    //printd(5, "AutoVLock::AutoVLock() this=%p\n", this);
}

AutoVLock::~AutoVLock() {
    //printd(5, "AutoVLock::~AutoVLock() this=%p size=%d\n", this, size());
    del();
    // a lock without member notifications or data breakpoint records ends with this one test (qore#5565)
    if (!priv) [[likely]] {
        return;
    }
    // the records of the writes of the members of watched objects for the other Programs are made after the lock is
    // released, so after the values are stored (qore#5565); the writing thread noted them before the store
    if (priv->data_watch_notes) {
        for (const DataWatchPendingNote& n : *priv->data_watch_notes) {
            qore_data_watch_publish_object_write(n);
        }
    }
    if (priv->notify_list) {
        ExceptionSink xsink2;

        for (qore_notify_list_t::iterator i = priv->notify_list->begin(), e = priv->notify_list->end(); i != e; ++i) {
            // run member notifications regardless of exception status
            //printd(5, "posting notification to object %p, member %s\n", i->obj, i->member.c_str());
            qore_object_ops(i->obj).execMemberNotification(i->member.c_str(), &xsink2);
        }
        // receivers that were kept alive over a native callback: their release can destroy them, after all of them have
        // been notified
        for (size_t i = 0; i < priv->handed_off; ++i) {
            (*priv->notify_list)[i].obj->deref(&xsink2);
        }
        // see add(); this runs no code
        for (const auto& notification : *priv->notify_list) {
            notification.obj->tDeref();
        }
        for (const auto& notification : priv->dropped) {
            notification.obj->tDeref();
        }
        xsink->assimilate(xsink2);
    }

    delete priv;
}

AutoVLock::operator bool() const {
    return lock.isSet();
}

void AutoVLock::del() {
    if (lock.isSet()) {
        lock.unlockAndClear();
        if (o) {
            o->tDeref();
            o = nullptr;
        }
    }
    assert(!o);
}

void qore_auto_vlock_ops::clearImpl(AutoVLock* b) {
    if (b->lock.isSet()) {
        b->lock.clear();
        if (b->o) {
            b->o = nullptr;
        }
    }
    assert(!b->o);
}

void qore_auto_vlock_ops::setImpl(AutoVLock* b, QoreVarRWLock* n_rwl) {
    assert(!b->lock.isSet());
    b->lock.set(n_rwl);
}

void qore_auto_vlock_ops::setImpl(AutoVLock* b, QoreObject* n_o, QoreVarRWLock* n_rwl) {
    assert(!b->lock.isSet());
    b->o = n_o;
    b->lock.set(n_rwl);
}

QoreObject* qore_auto_vlock_ops::getObjectImpl(AutoVLock* b) {
    return b->o;
}

void qore_auto_vlock_ops::addMemberNotificationImpl(AutoVLock* b, QoreObject* obj, const char* member) {
    // ignore member notifications for updates made within the class
    if (obj == runtime_get_stack_object() || !qore_object_ops(obj).hasMemberNotification()) {
        return;
    }

    if (!b->priv) {
        b->priv = new qore_avl_private;
    }

    b->priv->add(obj, member);
}

void qore_auto_vlock_ops::addDataWatchNoteImpl(AutoVLock* b, const DataWatchPendingNote& note) {
    // with no memory for the record, it is made now, before the value is stored: a comparison that it starts can then
    // find the old value; the change is then reported with a later record of the object, which the writing thread
    // makes at its next event if it has events of a Program with watches, and otherwise only a later write makes
    try {
        if (!b->priv) {
            b->priv = new qore_avl_private;
        }
        b->priv->addDataWatchNote(note);
    } catch (std::bad_alloc&) {
        qore_data_watch_publish_object_write(note);
    }
}

void qore_auto_vlock_ops::dropMemberNotificationsImpl(AutoVLock* b) {
    if (b->priv) {
        b->priv->drop();
    }
}

VLock::VLock(int tid) : waiting_on(nullptr), tid(tid) {

}

// its TID is not one of a thread
VLock::VLock(UnknownHolder) : waiting_on(nullptr), tid(std::numeric_limits<int>::max()), fork_generation(NoGeneration) {
}

// never destroyed: a lock can refer to it for as long as it exists.  Not a static object of the function, whose
// initialization another thread could have been making at the moment of fork()
static QoreNeverDestroyed<VLock> qore_unknown_lock_holder{VLock::UnknownHolder()};

VLock* VLock::unknownHolder() {
    return &qore_unknown_lock_holder.value;
}

int VLock::condWait(QoreCondition& cond, AbstractSmartLock* asl, int64 timeout_ms) {
    if (!cancel_op) {
        return timeout_ms ? cond.wait2(&asl->asl_lock, timeout_ms) : cond.wait(&asl->asl_lock);
    }
    uint64_t gen = cond.getSignalGen();
    int rc = cond.waitWithInterrupt(&asl->asl_lock, timeout_ms ? timeout_ms : -1);
    if (rc == QORE_COND_RESULT_INTERRUPTED) {
        // a signal can have woken this thread before the request came, and the caller does not act on it: another
        // waiter gets it.  At worst that is one wake-up too many, which every waiter must expect
        if (cond.getSignalGen() != gen) {
            cond.signal();
        }
        return QORE_VLOCK_WAIT_CANCELLED;
    }
    return rc == QORE_COND_RESULT_TIMEOUT ? ETIMEDOUT : 0;
}

int VLock::waitIntern(QoreCondition& cond, AbstractSmartLock* asl, ExceptionSink* xsink, int timeout_ms) {
    int rc = condWait(cond, asl, timeout_ms);
    if (rc != QORE_VLOCK_WAIT_CANCELLED) {
        return rc;
    }
    // a request that is not to be delivered (out of the thread's scope, now dropped) leaves the caller to recheck
    // the lock and wait again
    return raiseCancel(xsink) ? -1 : 0;
}

int VLock::raiseVanished(const AbstractSmartLock* asl, const VLock* holder, ExceptionSink* xsink) const {
    if (holder->isUnknownHolder()) {
        xsink->raiseException("LOCK-ERROR", "TID %d cannot use the %s object: another thread was changing it when this "
            "process was created with fork(), so the threads that hold it are not known, and it is never released",
            tid, asl->getName());
        return -1;
    }
    xsink->raiseException("LOCK-ERROR", "TID %d cannot acquire the %s object: it was held by TID %d when this process "
        "was created with fork(); this thread does not exist in this process and can never release it", tid,
        asl->getName(), holder->tid);
    return -1;
}

int VLock::waitOn(AbstractSmartLock* asl, VLock* vl, ExceptionSink* xsink, int timeout_ms) {
    // with a timeout as well: waiting for it would only delay the error
    if (vl->isVanished()) [[unlikely]] {
        return raiseVanished(asl, vl, xsink);
    }
    assert(!waiting_on.load());
    waiting_on.store(asl);
#ifdef DEBUG
    qore_dbg_note_lock_wait(asl, tid);
#endif

    int rc = 0;
    AbstractSmartLock* vl_wait = vl->waiting_on.load();
    //printd(5, "VLock::waitOn(asl=%p) vl_wait=%p other_tid=%d\n", asl, vl_wait, vl->tid);
    if (vl_wait && find(vl_wait)) {
        // NOTE: we throw an exception here anyway as a deadlock is a programming mistake and therefore should be
        // visible to the programmer (even if it really wouldn't technically deadlock at this point due to the
        // timeout)
        if (timeout_ms) {
            xsink->raiseException("THREAD-DEADLOCK", "TID %d and %d would deadlock on the same resources; this "
                "represents a programming error, so, even though a %s method was called with a timeout and therefore "
                "would not technically deadlock at this point, this exception is thrown anyway", vl->tid, tid,
                asl->getName());
        } else {
            xsink->raiseException("THREAD-DEADLOCK", "TID %d and %d have deadlocked trying to acquire the same "
                "resources", vl->tid, tid);
        }
        rc = -1;
    }

    if (!rc) {
        //printd(0, "AbstractSmartLock::block() this=%p asl=%p about to block on VRMutex owned by TID %d\n", this,
        //    asl, vl ? vl->tid : -1);
        rc = waitIntern(asl->asl_cond, asl, xsink, timeout_ms);
        //printd(0, "AbstractSmartLock::block() this=%p asl=%p regrabbed lock\n", this, asl);
    }

    waiting_on.store(nullptr);
    return rc;
}

int VLock::waitOn(AbstractSmartLock* asl, QoreCondition *cond, VLock* vl, ExceptionSink* xsink, int timeout_ms) {
    // with a timeout as well: waiting for it would only delay the error
    if (vl->isVanished()) [[unlikely]] {
        return raiseVanished(asl, vl, xsink);
    }
    assert(!waiting_on.load());
    waiting_on.store(asl);
#ifdef DEBUG
    qore_dbg_note_lock_wait(asl, tid);
#endif

    int rc = 0;
    AbstractSmartLock* vl_wait = vl->waiting_on.load();
    //printd(5, "VLock::waitOn(asl=%p) vl_wait=%p other_tid=%d\n", asl, vl_wait, vl->tid);
    if (vl_wait && find(vl_wait)) {
        // NOTE: we throw an exception here anyway as a deadlock is a programming mistake and therefore should be
        // visible to the programmer (even if it really wouldn't technically deadlock at this point due to the
        // timeout)
        if (timeout_ms) {
            xsink->raiseException("THREAD-DEADLOCK", "TID %d and %d would deadlock on the same resources; this "
                "represents a programming error, so, even though a %s method was called with a timeout and therefore "
                "would not technically deadlock at this point, this exception is thrown anyway", vl->tid, tid,
                asl->getName());
        } else {
            xsink->raiseException("THREAD-DEADLOCK", "TID %d and %d have deadlocked trying to acquire the same "
                "resources", vl->tid, tid);
        }
        rc = -1;
    }

    if (!rc) {
        //printd(0, "AbstractSmartLock::block() this=%p asl=%p about to block on VRMutex owned by TID %d\n", this,
        //    asl, vl ? vl->tid : -1);
        rc = waitIntern(*cond, asl, xsink, timeout_ms);
        //printd(0, "AbstractSmartLock::block() this=%p asl=%p regrabbed lock\n", this, asl);
    }

    waiting_on.store(nullptr);
    return rc;
}

int VLock::waitOn(AbstractSmartLock* asl, vlock_map_t& vmap, ExceptionSink* xsink, int timeout_ms) {
    for (const auto& i : vmap) {
        if (i.second->isVanished()) [[unlikely]] {
            return raiseVanished(asl, i.second, xsink);
        }
    }
    assert(!waiting_on.load());
    waiting_on.store(asl);
#ifdef DEBUG
    qore_dbg_note_lock_wait(asl, tid);
#endif

    int rc = 0;
    for (vlock_map_t::iterator i = vmap.begin(), e = vmap.end(); i != e; ++i) {
        AbstractSmartLock* vl_wait = i->second->waiting_on.load();
        //printd(5, "VLock::waitOn(asl=%p, vmap size=%d) vl_wait=%p other_tid=%d\n", asl, vmap.size(), vl_wait,
        //    i->second->tid);
        if (vl_wait && find(vl_wait)) {
            // NOTE: we throw an exception here anyway as a deadlock is a programming mistake and therefore should be
            // visible to the programmer (even if it really wouldn't technically deadlock at this point due to the
            // timeout)
            if (timeout_ms) {
                xsink->raiseException("THREAD-DEADLOCK", "TID %d and %d would deadlock on the same resources; this "
                    "represents a programming error, so, even though a %s method was called with a timeout and "
                    "therefore would not technically deadlock at this point, this exception is thrown anyway",
                    i->second->tid, tid, asl->getName());
            } else {
                xsink->raiseException("THREAD-DEADLOCK", "TID %d and %d have deadlocked trying to acquire the same "
                    "resources", i->second->tid, tid);
            }
            rc = -1;
            break;
        }
    }

    if (!rc) {
        //printd(0, "AbstractSmartLock::block() this=%p asl=%p about to block on VRMutex owned by TID %d\n", this,
        //    asl, vl ? vl->tid : -1);
        rc = waitIntern(asl->asl_cond, asl, xsink, timeout_ms);
        //printd(0, "AbstractSmartLock::block() this=%p asl=%p regrabbed lock\n", this, asl);
    }

    waiting_on.store(nullptr);
    return rc;
}

#ifdef DEBUG
void VLock::show(class VLock* vl) const {
    //printd(0, "VLock::show() this=%p, vl=%p vl->waiting_on=%p (in this=%p)\n", this, vl, vl ? vl->waiting_on : 0, vl ? find(vl->waiting_on) : 0);
}
#endif

void VLock::push(AbstractSmartLock* g) {
    //printd(5, "VLock::push() this=%p asl=%p size=%d\n", this, g, size());
    purge();
    if (size() == room) [[unlikely]] {
        size_t n = room ? room * 2 : 4;
        {
            AutoLocker al(deleted_lck);
            deleted.reserve(n);
        }
        reserve(n);
        room = n;
    }
    push_back(g);
}

int VLock::pop(AbstractSmartLock* g) {
    // the thread can have been changing the list when the process was created
    if (isVanished()) [[unlikely]] {
        return 0;
    }
    purge();
    if (!empty() && g == back()) {
        pop_back();
        return 0;
    }

    // the lock is missing only if a thread of the parent process was deleting it at the moment of fork()
    for (auto i = rbegin(), e = rend(); i != e; ++i) {
        if (*i == g) {
            erase(std::next(i).base());
            break;
        }
    }
    return -1;
}

void VLock::removeDeleted(AbstractSmartLock* g) {
    if (isVanished()) {
        return;
    }
    if (this == getVLock()) {
        pop(g);
        return;
    }
    AutoLocker al(deleted_lck);
    assert(deleted.size() < deleted.capacity());
    deleted.push_back(g);
    has_deleted.store(true, std::memory_order_release);
}

void VLock::purgeIntern() {
    AutoLocker al(deleted_lck);
    for (AbstractSmartLock* g : deleted) {
        auto i = std::find(begin(), end(), g);
        if (i != end()) {
            erase(i);
        }
    }
    deleted.clear();
    has_deleted.store(false, std::memory_order_relaxed);
}

AbstractSmartLock* VLock::find(AbstractSmartLock* g) {
    purge();
    for (auto& i : *this) {
        if (i == g) {
            return g;
        }
    }
    return nullptr;
}
