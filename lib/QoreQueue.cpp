/*
    QoreQueue.cpp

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
#include <qore/QoreQueue.h>
#include "qore/intern/QoreQueueIntern.h"
#include "qore/intern/HttpStreamConsumeHook.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/VLock.h"

#include <cerrno>
#include <mutex>
#include <new>
#include <sys/time.h>
#include <utility>

void Queue::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        priv->destructor(xsink);
        delete this;
    }
}

bool qore_queue_private::renew() {
    std::lock_guard<std::mutex> lg(qore_condition_ops::getRenewLock());
    if (waiting_generation.load(std::memory_order_relaxed) == qore_fork_get_generation()) {
        // another thread of this process used the queue at the same time
        return false;
    }
    // a thread that holds the lock here does not exist: each one of this process comes through this function first
    const bool whole = !l.trylock();
    if (whole) {
        l.unlock();
    } else {
        // nothing of the old state is read, released or destroyed; the object's scan count can include the queue for
        // ever, which only makes scans look at it
        head = nullptr;
        tail = nullptr;
        new (&consume_hook) std::shared_ptr<QoreConsumeHook>();
        new (&room_listeners) std::vector<std::shared_ptr<QoreQueueRoomListener>>();
        room_wanted = false;
        room_below = 0;
        new (&err) std::string();
        desc = nullptr;
        err_pgm_id = 0;
        err_sandboxed = false;
        err_host_origin = false;
        scan_count = 0;
        scan_holder = nullptr;
        if (getLenIntern() != Queue_Deleted) {
            setLenIntern(0);
            // short enough to be stored in the string itself, so this cannot fail.  Memory could be allocated with the
            // renew lock held, as QoreChannel::renew() does
            err = "QUEUE-ERROR";
        }
        l.reinitAfterFork();
    }
    read_waiting.store(0, std::memory_order_relaxed);
    write_waiting.store(0, std::memory_order_relaxed);
    qore_condition_ops(read_cond).reinitAfterFork();
    qore_condition_ops(write_cond).reinitAfterFork();
    // marks the queue as one of this process, so it comes last: another thread that sees it does not come here
    waiting_generation.store(qore_fork_get_generation(), std::memory_order_release);
    return !whole;
}

#ifdef DEBUG
void qore_queue_private::dbgHold(bool changing, const std::function<void ()>& f) {
    Locker al(*this);
    QoreDbgHalfChanged state;
    if (changing) {
        state.add(&head, sizeof head);
        state.add(&tail, sizeof tail);
        state.add(&consume_hook, sizeof consume_hook);
        state.add(&room_listeners, sizeof room_listeners);
        state.add(&err, sizeof err);
        state.add(&desc, sizeof desc);
        state.add(&scan_count, sizeof scan_count);
        state.add(&scan_holder, sizeof scan_holder);
    }
    f();
    state.restore();
}
#endif

void qore_queue_private::destructor(ExceptionSink* xsink) {
    // tells the room listeners that the queue no longer takes values, after the lock (issue #5859)
    QoreQueueRoomNotifier rn;
    // declared before the lock, so that the weak reference is released after it
    ScanHolderRelease release;
    // reports the values dropped to the consume hook after the lock is released (see QoreConsumeHook)
    QoreConsumeNotifier cn;
    // declared before the lock, so that the values are released after it
    NodeListRelease values(xsink);
    Locker al(*this);
    // a second call finds nothing left to do, as the call at the last release after the destructor of the object
    if (getLenIntern() == Queue_Deleted) {
        return;
    }
    if (unsigned rw = getReadWaitingIntern()) {
        xsink->raiseException("QUEUE-ERROR", "Queue deleted while there %s %d waiting thread%s for reading", rw == 1 ? "is" : "are", rw, rw == 1 ? "" : "s");
        read_cond.broadcast();
    }
    if (unsigned ww = getWriteWaitingIntern()) {
        xsink->raiseException("QUEUE-ERROR", "Queue deleted while there %s %d waiting thread%s for writing", ww == 1 ? "is" : "are", ww, ww == 1 ? "" : "s");
        write_cond.broadcast();
    }

    uncountAllIntern(release);
    measureAllIntern(cn);
    takeAllIntern(values);
    setLenIntern(Queue_Deleted);
    roomClosedIntern(rn);
    if (desc) {
        desc->deref();
        desc = nullptr;
    }
}

void qore_queue_private::measureAllIntern(QoreConsumeNotifier& cn) {
    if (!consume_hook) {
        return;
    }
    size_t bytes = 0;
    for (QoreQueueNode* n = head; n; n = n->next) {
        bytes += consume_hook->measure(n->node);
    }
    cn.set(consume_hook, bytes);
}

void qore_queue_private::setConsumeHook(std::shared_ptr<QoreConsumeHook> hook) {
    Locker al(*this);
    consume_hook = std::move(hook);
}

std::shared_ptr<QueueItemConsumeHook> qore_queue_private::getItemConsumeHook() {
    // released after the lock
    std::shared_ptr<QoreConsumeHook> inherited;
    Locker al(*this);
    std::shared_ptr<QueueItemConsumeHook> rv = std::dynamic_pointer_cast<QueueItemConsumeHook>(consume_hook);
    // a queue whose items no stream reports yet; any other hook would not know the items
    assert(rv || !consume_hook);
    if (!rv || rv->isInherited()) {
        // the hook of a parent process does nothing in this one: the streams of this process have one of their own, and
        // the items of the parent's streams are reported to nobody here
        rv = std::make_shared<QueueItemConsumeHook>();
        inherited = std::exchange(consume_hook, rv);
    }
    return rv;
}

void qore_queue_private::forgetRefusedItem(const AbstractQoreNode* node) {
    std::shared_ptr<QueueItemConsumeHook> hook;
    {
        Locker al(*this);
        hook = std::dynamic_pointer_cast<QueueItemConsumeHook>(consume_hook);
    }
    if (hook) {
        hook->forget(node);
    }
}

void qore_queue_private::takeAllIntern(NodeListRelease& release) {
    assert(!release.head);
    release.head = head;
    head = nullptr;
    tail = nullptr;
}

qore_queue_private::NodeListRelease::~NodeListRelease() {
    while (head) {
        printd(5, "qore_queue_private::NodeListRelease::~NodeListRelease() deleting %p (node '%s' %d)\n", head,
            head->node.getTypeName(), head->node.getType());
        QoreQueueNode* w = head->next;
        head->del(xsink);
        head = w;
    }
}

qore_queue_private::ScanHolderRelease::~ScanHolderRelease() {
    if (obj) {
        obj->tDeref();
    }
}

void qore_queue_private::markRemovedIntern() {
    // the queue only reports its values to a scan while it has a scan holder (see scanMembers())
    if (scan_holder) {
        scan_holder->edgesRemoved();
    }
}

void qore_queue_private::countIntern(QoreObject& self) {
    qore_object_private* obj = qore_object_private::get(self);
    if (!scan_count++) {
        assert(!scan_holder);
        // the object's count follows the queue's under the lock (see scan_count)
        obj->incScanPrivateData();
        obj->tRef();
        scan_holder = obj;
    } else {
        // a queue is the private data of one object
        assert(scan_holder == obj);
    }
}

void qore_queue_private::uncountIntern(ScanHolderRelease& release) {
    assert(scan_count > 0);
    assert(scan_holder);
    if (!--scan_count) {
        releaseScanHolderIntern(release);
    }
}

void qore_queue_private::uncountAllIntern(ScanHolderRelease& release) {
    if (scan_count) {
        scan_count = 0;
        releaseScanHolderIntern(release);
    }
}

void qore_queue_private::releaseScanHolderIntern(ScanHolderRelease& release) {
    assert(!scan_count);
    assert(scan_holder);
    // the object's count follows the queue's under the lock (see scan_count)
    scan_holder->decScanPrivateData();
    assert(!release.obj);
    release.obj = scan_holder;
    scan_holder = nullptr;
}

int qore_queue_private::waitReadIntern(ExceptionSink *xsink, int timeout_ms) {
    // a wait that ends without data waits again only for the rest of the timeout
    QoreWaitDeadline deadline(timeout_ms);
    // if there is no data, then wait for condition variable
    while (!head) {
        if (!err.empty()) {
            raiseErrorIntern(xsink);
            return QW_ERROR;
        }

        int rc;
        // issue #4077: do not call QoreCondition::wait() with a negative timeout value
        if (timeout_ms >= 0) {
            // Queue semantics: 0 = infinite wait, but waitWithInterrupt uses -1 for infinite
            int64 cond_timeout = (timeout_ms == 0) ? -1 : timeout_ms;
            if (deadline.active() && !(cond_timeout = deadline.remainingMs())) {
                rc = QORE_COND_RESULT_TIMEOUT;
            } else {
                incWaitingIntern(read_waiting);
                {
                    // a quiescent wait: no type read through a derived type is held across it (issue #6419)
                    QoreTypeQuiescentWaitHelper qwh;
                    // Use interruptible wait for sandbox support
                    rc = read_cond.waitWithInterrupt(l, cond_timeout, xsink);
                }
                decWaitingIntern(read_waiting);
            }
            // Check for interrupt
            if (rc == QORE_COND_RESULT_INTERRUPTED) {
                // the signal of a value can have woken this thread: it is for the next reader then
                if (head && getReadWaitingIntern()) {
                    read_cond.signal();
                }
                return QW_ERROR;  // Exception already raised
            }
        } else {
            rc = QORE_COND_RESULT_TIMEOUT;
        }

        // a value that came when the timeout ended is taken, as its signal can have woken this thread
        if (rc == QORE_COND_RESULT_TIMEOUT && !head && getLenIntern() != Queue_Deleted) {
#ifdef DEBUG
            // if an error has occurred, then it must be due to a timeout
            if (!timeout_ms)
                printd(0, "qore_queue_private::waitReadIntern(timeout_ms=0) this: %p pthread_cond_wait() returned rc: %d\n", this, rc);
#endif
            assert(timeout_ms);
            return QW_TIMEOUT;
        }

        if (getLenIntern() == Queue_Deleted) {
            xsink->raiseException("QUEUE-ERROR", "Queue has been deleted in another thread");
            return QW_DEL;
        }
    }

    if (!err.empty()) {
        raiseErrorIntern(xsink);
        return QW_ERROR;
    }

    return 0;
}

int qore_queue_private::waitToStoreIntern(SafeLocker& sl, ExceptionSink* xsink, int timeout_ms, bool& to,
        QoreStoredValueCheck* check) {
    if (checkWriteIntern(xsink)) {
        return -1;
    }
    // for all waits together
    QoreWaitDeadline deadline(timeout_ms);
    while (true) {
        // tested before the wait, so that a refused value does not wait, and after it, as the object can be registered
        // meanwhile; see QoreStoredValueCheck for why no value is stored unchecked
        if (check && check->neededLocked()) [[unlikely]] {
            sl.unlock();
            int rc = check->run(xsink);
            // the check releases values, whose destructors can run code that calls fork(): the lock can be one of
            // another process
            enter();
            sl.lock();
            if (rc) {
                // the wake-up of an entry that became free can have woken this thread: it is for the next one then
                if (getLenIntern() != Queue_Deleted && getLenIntern() < max) {
                    signalWritersIntern(1);
                }
                return -1;
            }
            // deleted or set to an error state meanwhile
            if (checkWriteIntern(xsink, true)) {
                return -1;
            }
        }
        int rc = waitWriteIntern(xsink, timeout_ms, deadline);
        if (rc) {
            to = rc == QW_TIMEOUT;
            return -1;
        }
        // the lock is held since the last wait ended
        if (!check || !check->neededLocked()) [[likely]] {
            return 0;
        }
    }
}

int qore_queue_private::waitWriteIntern(ExceptionSink *xsink, int timeout_ms, const QoreWaitDeadline& deadline) {
    // if the queue is full, then wait for condition variable; a wait that ends with the queue still full waits again
    // only for the rest of the timeout
    while (max > 0 && getLenIntern() >= max) {
        if (!err.empty()) {
            raiseErrorIntern(xsink);
            return QW_ERROR;
        }

        int rc;
        // issue #4077: do not call QoreCondition::wait() with a negative timeout value
        if (timeout_ms >= 0) {
            // Queue semantics: 0 = infinite wait, but waitWithInterrupt uses -1 for infinite
            int64 cond_timeout = (timeout_ms == 0) ? -1 : timeout_ms;
            if (deadline.active() && !(cond_timeout = deadline.remainingMs())) {
                rc = QORE_COND_RESULT_TIMEOUT;
            } else {
                incWaitingIntern(write_waiting);
                // Use interruptible wait for sandbox support
                rc = write_cond.waitWithInterrupt(l, cond_timeout, xsink);
                decWaitingIntern(write_waiting);
            }
            // Check for interrupt
            if (rc == QORE_COND_RESULT_INTERRUPTED) {
                // the signal of an entry that became free can have woken this thread: it is for the next writer then
                if (getLenIntern() != Queue_Deleted && getLenIntern() < max) {
                    signalWritersIntern(1);
                }
                return QW_ERROR;  // Exception already raised
            }
        } else {
            rc = QORE_COND_RESULT_TIMEOUT;
        }

        // an entry that became free when the timeout ended is used, as its signal can have woken this thread
        if (rc == QORE_COND_RESULT_TIMEOUT && getLenIntern() >= max) {
#ifdef DEBUG
            // if an error has occurred, then it must be due to a timeout
            if (!timeout_ms)
                printd(0, "qore_queue_private::waitWriteIntern(timeout_ms=0) this: %p pthread_cond_wait() returned rc: %d\n", this, rc);
#endif
            assert(timeout_ms);
            return QW_TIMEOUT;
        }

        if (getLenIntern() == Queue_Deleted) {
            xsink->raiseException("QUEUE-ERROR", "Queue has been deleted in another thread");
            return QW_DEL;
        }
    }

    if (!err.empty()) {
        raiseErrorIntern(xsink);
        return QW_ERROR;
    }

    return 0;
}

void qore_queue_private::pushNode(QoreValue v) {
    if (!head) {
        head = new QoreQueueNode(v, nullptr, nullptr, sb_owner.get());
        tail = head;
    } else {
        QoreQueueNode* qn = new QoreQueueNode(v, tail, nullptr, sb_owner.get());
        tail->next = qn;
        tail = qn;
    }
    addLenIntern(1);

    //printd(5, "qore_queue_private::pushNode(%p '%s') this: %p head: %p (%p) tail: %p (%p) read_waiting: %d len: %d\n", v, get_type_name(v), this, head, head->node, tail, tail->node, read_waiting, len);
}

void qore_queue_private::pushIntern(QoreValue v) {
    pushNode(v);
    //printd(5, "qore_queue_private::push_internal(%p) this: %p head: %p (%p) tail: %p (%p) waiting: %d len: %d\n", v, this, head, head->node, tail, tail->node, waiting, len);

    // signal waiting thread to wakeup and process event
    if (getReadWaitingIntern()) {
        read_cond.signal();
    }
}

void qore_queue_private::insertIntern(QoreValue v) {
    if (!head) {
        head = new QoreQueueNode(v, nullptr, nullptr, sb_owner.get());
        tail = head;
    } else {
        QoreQueueNode* qn = new QoreQueueNode(v, nullptr, head, sb_owner.get());
        head->prev = qn;
        head = qn;
    }
    addLenIntern(1);

    //printd(5, "qore_queue_private::insertIntern(%p) this: %p head: %p (%p) tail: %p (%p) waiting: %d len: %d\n", v, this, head, head->node, tail, tail->node, waiting, len);

    // signal waiting thread to wakeup and process event
    if (getReadWaitingIntern()) {
        read_cond.signal();
    }
}

void qore_queue_private::raiseErrorIntern(ExceptionSink* xsink) {
    if (!desc) {
        // see renew()
        xsink->raiseException(err.c_str(), "the Queue cannot be used: another thread was using it when this process was "
            "created with fork(), so its values are not known; Queue::clearError() makes it an empty Queue that can be "
            "used");
        return;
    }
    xsink->raiseException(err.c_str(), desc->stringRefSelf());
    // the text that sandboxed code chose is reported marked, whoever reads from or writes to the queue (qore#7139)
    if (err_sandboxed) {
        qore_mark_last_exception_sandboxed(*xsink, err_pgm_id);
    }
    // the paths of the host in the text of trusted code are scrubbed for restricted code (qore#9181)
    qore_set_last_exception_host_origin(*xsink, err_host_origin);
}

int qore_queue_private::checkWriteIntern(ExceptionSink* xsink, bool always_error) {
    if (getLenIntern() == Queue_Deleted) {
        if (always_error) {
            xsink->raiseException("QUEUE-ERROR", "Queue has been deleted in another thread");
        }
        return -1;
    }
    if (!err.empty()) {
        raiseErrorIntern(xsink);
        return -1;
    }
    return 0;
}

void qore_queue_private::pushAndTakeRef(QoreValue n) {
    adoptPut(n);
    {
        Locker al(*this);
        if (getLenIntern() != Queue_Deleted && err.empty()) {
            assert(max == -1);

            printd(5, "qore_queue_private::pushAndTakeRef('%s') this: %p\n", n.getTypeName(), this);
            // the queue takes the reference
            pushIntern(n);
            return;
        }
    }

    // a deleted queue or a queue in an error state does not take the value, so the reference is released here,
    // outside the lock; this API has no exception sink, so any exception is reported by the temporary one
    if (const AbstractQoreNode* node = n.getInternalNode()) {
        forgetRefusedItem(node);
    }
    ExceptionSink xsink;
    n.discard(&xsink);
}

QoreQueue::TryPushResult qore_queue_private::tryPush(ExceptionSink* xsink, QoreValue n, bool ignore_max) {
    // data that waits for room is charged as well: it is kept for this queue
    adoptPut(n);
    QoreQueue::TryPushResult rv;
    {
        Locker al(*this);
        if (getLenIntern() == Queue_Deleted) {
            rv = QoreQueue::QTP_DELETED;
        } else if (!err.empty()) {
            raiseErrorIntern(xsink);
            rv = QoreQueue::QTP_REFUSED;
        } else if (!ignore_max && max > 0 && getLenIntern() >= max) {
            // the caller keeps the value; the next value taken tells the room listeners
            room_wanted = true;
            return QoreQueue::QTP_FULL;
        } else {
            // the queue takes the reference
            pushIntern(n);
            return QoreQueue::QTP_PUSHED;
        }
    }
    // a deleted queue or a queue in an error state takes the value and releases it, outside the lock
    if (const AbstractQoreNode* node = n.getInternalNode()) {
        forgetRefusedItem(node);
    }
    n.discard(xsink);
    return rv;
}

void qore_queue_private::addRoomListener(std::shared_ptr<QoreQueueRoomListener> listener) {
    Locker al(*this);
    room_listeners.push_back(std::move(listener));
}

bool qore_queue_private::armRoomBelow(size_t limit) {
    Locker al(*this);
    int len = getLenIntern();
    // a deleted queue takes no more values: it has room, and its listeners were told
    if (len < 0 || static_cast<size_t>(len) < limit) {
        return true;
    }
    room_wanted = true;
    room_below = limit;
    return false;
}

void qore_queue_private::removeRoomListener(const QoreQueueRoomListener* listener) {
    // the listener removed is released after the lock
    std::shared_ptr<QoreQueueRoomListener> removed;
    Locker al(*this);
    for (auto i = room_listeners.begin(), e = room_listeners.end(); i != e; ++i) {
        if (i->get() == listener) {
            removed = std::move(*i);
            room_listeners.erase(i);
            break;
        }
    }
}

void qore_queue_private::countValues(QoreObject& self) {
    Locker al(*this);
    assert(!scan_count);
    for (QoreQueueNode* w = head; w; w = w->next) {
        if (needs_scan(w->node)) {
            w->scan_counted = true;
            countIntern(self);
            // no scan follows the new edge (Pattern B in design/dgc.md)
            qore_dgc_value_stored(*qore_object_private::get(self), w->node);
        }
    }
}

void qore_queue_private::push(ExceptionSink* xsink, QoreObject* self, QoreValue n, int timeout_ms, bool& to,
        QoreStoredValueCheck* check) {
    to = false;
    ValueHolder holder(n, xsink);
    // released after the lock and before the value
    RefusedItemGuard refused(*this, n);

    {
        Locker sl(*this);
        if (waitToStoreIntern(sl, xsink, timeout_ms, to, check)) {
            return;
        }

        pushIntern(holder.release());
        refused.queued();
        if (self && needs_scan(n)) {
            tail->scan_counted = true;
            countIntern(*self);
            // no scan follows the new edge (Pattern B in design/dgc.md); marked under the lock, as another thread
            // can take the value and release it as soon as the lock is released
            qore_dgc_value_stored(*qore_object_private::get(*self), n);
#ifdef DEBUG
            // tests hold the push here, with the lock held, while another thread releases a reference and scans
            if (qore_dbg_queue_push_locked_hook_t hook = qore_dbg_queue_push_locked_hook.load()) {
                hook(self);
            }
#endif
        }
    }
}

#ifdef DEBUG
std::atomic<qore_dbg_queue_push_locked_hook_t> qore_dbg_queue_push_locked_hook{nullptr};
#endif

void qore_queue_private::insert(ExceptionSink* xsink, QoreObject* self, QoreValue n, int timeout_ms, bool& to,
        QoreStoredValueCheck* check) {
    to = false;
    ValueHolder holder(n, xsink);
    // released after the lock and before the value
    RefusedItemGuard refused(*this, n);

    {
        Locker sl(*this);
        if (waitToStoreIntern(sl, xsink, timeout_ms, to, check)) {
            return;
        }

        insertIntern(holder.release());
        refused.queued();
        if (self && needs_scan(n)) {
            head->scan_counted = true;
            countIntern(*self);
            // no scan follows the new edge (Pattern B in design/dgc.md); marked under the lock, as another thread
            // can take the value and release it as soon as the lock is released
            qore_dgc_value_stored(*qore_object_private::get(*self), n);
        }
    }
}

QoreValue qore_queue_private::shift(ExceptionSink* xsink, QoreObject* self, int timeout_ms, bool& to) {
    to = false;
    QoreValue rv{};
    {
        // tells the room listeners that the queue has room, after the lock (issue #5859)
        QoreQueueRoomNotifier rn;
        // reports the value taken to the consume hook after the lock is released (see QoreConsumeHook)
        QoreConsumeNotifier cn;
        // declared before the lock, so that the weak reference is released after it
        ScanHolderRelease release;
        Locker sl(*this);

        if (checkWriteIntern(xsink, true)) {
            return QoreValue();
        }

#ifdef DEBUG
        //if (!head) printd(5, "qore_queue_private::shift(timeout_ms: %d) WAITING this: %p head: %p tail: %p waiting: %d len: %d\n", timeout_ms, this, head, tail, waiting, len);
#endif

        {
            int rc = waitReadIntern(xsink, timeout_ms);
            if (rc == QW_TIMEOUT) {
                to = true;
            }
            if (rc) {
                return QoreValue();
            }
        }

        //printd(5, "qore_queue_private::shift() GOT DATA this: %p head: %p (rv: %p '%s') tail: %p (%p) write_waiting: %d len: %d\n", this, head, head->node, get_type_name(head->node), tail, tail->node, write_waiting, len);

        QoreQueueNode* n = head;
        head = head->next;
        if (!head) {
            tail = nullptr;
        } else {
            head->prev = nullptr;
        }

        addLenIntern(-1);
        roomIntern(rn);
        if (getWriteWaitingIntern()) {
            write_cond.signal();
        }

        // the value is handed to the caller with the queue's reference, which the object's recursive set may count
        // as internal: marked under the lock, before the caller can release it (see RObject::remove_gen)
        if (needs_scan(n->node)) {
            markRemovedIntern();
        }

        // the scan count is maintained under the lock, as in push() and insert(); the queue holds the object
        // whose count includes it, so a value taken through the C++ API without the Queue object is uncounted too
        if (n->scan_counted) {
            assert(!self || qore_object_private::get(*self) == scan_holder);
            uncountIntern(release);
        }

        if (consume_hook) {
            cn.set(consume_hook, consume_hook->measure(n->node));
        }
        sl.unlock();
        rv = n->takeAndDel();
    }

    return rv;
}

QoreValue qore_queue_private::pop(ExceptionSink* xsink, QoreObject* self, int timeout_ms, bool& to) {
    to = false;
    QoreValue rv{};
    {
        // tells the room listeners that the queue has room, after the lock (issue #5859)
        QoreQueueRoomNotifier rn;
        // reports the value taken to the consume hook after the lock is released (see QoreConsumeHook)
        QoreConsumeNotifier cn;
        // declared before the lock, so that the weak reference is released after it
        ScanHolderRelease release;
        Locker sl(*this);

        if (checkWriteIntern(xsink, true)) {
            return QoreValue();
        }

        {
            int rc = waitReadIntern(xsink, timeout_ms);
            if (rc == QW_TIMEOUT) {
                to = true;
            }
            if (rc) {
                return QoreValue();
            }
        }

        QoreQueueNode* n = tail;
        tail = tail->prev;
        if (!tail) {
            head = nullptr;
        } else {
            tail->next = nullptr;
        }

        addLenIntern(-1);
        roomIntern(rn);
        if (getWriteWaitingIntern()) {
            write_cond.signal();
        }

        // the value is handed to the caller with the queue's reference, which the object's recursive set may count
        // as internal: marked under the lock, before the caller can release it (see RObject::remove_gen)
        if (needs_scan(n->node)) {
            markRemovedIntern();
        }

        // the scan count is maintained under the lock, as in push() and insert(); the queue holds the object
        // whose count includes it, so a value taken through the C++ API without the Queue object is uncounted too
        if (n->scan_counted) {
            assert(!self || qore_object_private::get(*self) == scan_holder);
            uncountIntern(release);
        }

        if (consume_hook) {
            cn.set(consume_hook, consume_hook->measure(n->node));
        }
        sl.unlock();
        rv = n->takeAndDel();
    }

    return rv;
}

void qore_queue_private::clear(ExceptionSink* xsink, QoreObject* self) {
    {
        // tells the room listeners that the queue has room, after the lock (issue #5859)
        QoreQueueRoomNotifier rn;
        // declared before the lock, so that the weak reference is released after it
        ScanHolderRelease release;
        // reports the values dropped to the consume hook after the lock is released (see QoreConsumeHook)
        QoreConsumeNotifier cn;
        // declared before the lock, so that the values are released after it
        NodeListRelease values(xsink);
        Locker al(*this);

        if (checkWriteIntern(xsink)) {
            return;
        }

        // A signalled reader remains in read_waiting until it reacquires this lock, so waiting
        // readers do not imply an empty queue. Check the data itself before skipping the clear.
        if (!head) {
            return;
        }

        // the queue holds the object whose count includes it, so a queue cleared through the C++ API without the
        // Queue object is uncounted too
        assert(!self || !scan_holder || qore_object_private::get(*self) == scan_holder);
        // the values are given up under the lock, and their release after it can take references that the
        // object's recursive set counts as internal (see RObject::remove_gen)
        markRemovedIntern();
        uncountAllIntern(release);

        measureAllIntern(cn);
        takeAllIntern(values);
        setLenIntern(0);
        roomIntern(rn);
        // every entry of the queue is free, however many values it held (it can hold more than its maximum; see
        // tryPush())
        signalWritersIntern(max);
    }
}

void qore_queue_private::setError(const char* n_err, const QoreStringNode* n_desc, QoreObject* self, ExceptionSink* xsink) {
    // whether code that is sandboxed or acts for sandboxed code chooses the text (qore#7139); not under the lock
    qore_program_id_t n_err_pgm_id = 0;
    const bool n_err_sandboxed = qore_code_origin_sandboxed(&n_err_pgm_id);
    // whether trusted code chooses the text, whose paths of the host restricted code gets by file name (qore#9181)
    const bool n_err_host_origin = qore_running_code_is_trusted();
    {
        // tells the room listeners that the queue no longer takes values, after the lock (issue #5859)
        QoreQueueRoomNotifier rn;
        // declared before the lock, so that the weak reference is released after it
        ScanHolderRelease release;
        // reports the values dropped to the consume hook after the lock is released (see QoreConsumeHook)
        QoreConsumeNotifier cn;
        // declared before the lock, so that the values are released after it
        NodeListRelease values(xsink);
        Locker al(*this);
        if (getLenIntern() == Queue_Deleted) {
            return;
        }

        err = n_err;
        if (desc) {
            desc->deref();
        }
        desc = n_desc->stringRefSelf();
        err_sandboxed = n_err_sandboxed;
        err_pgm_id = n_err_pgm_id;
        err_host_origin = n_err_host_origin;

        // the queue holds the object whose count includes it, so a queue cleared through the C++ API without the
        // Queue object is uncounted too
        assert(!self || !scan_holder || qore_object_private::get(*self) == scan_holder);
        // the values are given up under the lock, and their release after it can take references that the
        // object's recursive set counts as internal (see RObject::remove_gen)
        markRemovedIntern();
        uncountAllIntern(release);

        // clear the queue
        measureAllIntern(cn);
        takeAllIntern(values);
        setLenIntern(0);
        roomClosedIntern(rn);

        if (getReadWaitingIntern()) {
            read_cond.broadcast();
        }
        if (getWriteWaitingIntern()) {
            write_cond.broadcast();
        }
    }
}

void qore_queue_private::clearError() {
    Locker al(*this);
    if (getLenIntern() == Queue_Deleted) {
        return;
    }

    err.clear();
    err_sandboxed = false;
    err_host_origin = false;
    err_pgm_id = 0;
    if (desc) {
        desc->deref();
        desc = nullptr;
    }
}

bool qore_queue_private::scanMembers(RObject& obj, RSetHelper& rsh) {
    // the lock is only tried: blocking here or returning true could cause a deadlock; a queue whose lock is held
    // cannot report its values, so the scan is made due again at its object (see design/dgc.md, "A container that a
    // scan finds locked")
    enter();
    if (l.trylock()) {
        rsh.containerContended(obj);
        return false;
    }
    AutoLocker al(l, true);

    // the values are only reported while the queue knows its object, so that every value it hands out after the
    // scan has read them marks the object (see scan_holder and RObject::remove_gen)
    if (!scan_count) {
        return false;
    }
    assert(&obj == scan_holder);

    QoreQueueNode* w = head;
    while (w) {
        //printd(5, "qore_object_private::checkIntern() scanning Queue value: '%s'\n", w->node.getFullTypeName());
        if (w->node.hasNode() && obj.scanCheck(rsh, w->node.getInternalNode())) {
            return true;
        }
        w = w->next;
    }

    return false;
}

void qore_queue_ops::setConsumeHookImpl(QoreQueue* b, std::shared_ptr<QoreConsumeHook> hook) {
    b->priv->setConsumeHook(std::move(hook));
}

std::shared_ptr<QueueItemConsumeHook> qore_queue_ops::getItemConsumeHookImpl(QoreQueue* b) {
    return b->priv->getItemConsumeHook();
}

QoreQueue::TryPushResult qore_queue_ops::tryPushImpl(QoreQueue* b, ExceptionSink* xsink, QoreValue n, bool ignore_max) {
    return b->priv->tryPush(xsink, n, ignore_max);
}

void qore_queue_ops::addRoomListenerImpl(QoreQueue* b, std::shared_ptr<QoreQueueRoomListener> listener) {
    b->priv->addRoomListener(std::move(listener));
}

bool qore_queue_ops::armRoomBelowImpl(QoreQueue* b, size_t limit) {
    return b->priv->armRoomBelow(limit);
}

void qore_queue_ops::removeRoomListenerImpl(QoreQueue* b, const QoreQueueRoomListener* listener) {
    b->priv->removeRoomListener(listener);
}

QoreQueue::QoreQueue(int n_max) : priv(new qore_queue_private(n_max)) {
}

QoreQueue::QoreQueue(const QoreQueue& orig) : priv(new qore_queue_private(*orig.priv)) {
}

// queues should not be deleted when other threads might
// be accessing them
QoreQueue::~QoreQueue() {
   delete priv;
}

// push at the end of the queue and take the reference - can only be used when len == -1
void QoreQueue::pushAndTakeRef(QoreValue n) {
   priv->pushAndTakeRef(n);
}

// push at the end of the queue
void QoreQueue::push(ExceptionSink* xsink, QoreObject* self, QoreValue n, int timeout_ms, bool* to) {
    bool timeout;
    priv->push(xsink, self, n, timeout_ms, timeout);
    if (to) {
        *to = timeout;
    }
}

void QoreQueue::push(ExceptionSink* xsink, QoreValue n, int timeout_ms, bool* to) {
    // only the library pushes without the queue's object
    priv->adoptPut(n);
    push(xsink, nullptr, n, timeout_ms, to);
}

// insert at the beginning of the queue
void QoreQueue::insert(ExceptionSink* xsink, QoreObject* self, QoreValue n, int timeout_ms, bool* to) {
    bool timeout;
    priv->insert(xsink, self, n, timeout_ms, timeout);
    if (to) {
        *to = timeout;
    }
}

void QoreQueue::insert(ExceptionSink* xsink, QoreValue n, int timeout_ms, bool* to) {
    insert(xsink, nullptr, n, timeout_ms, to);
}

QoreValue QoreQueue::shift(ExceptionSink* xsink, int timeout_ms, bool* to) {
    bool timeout;
    QoreValue rv = priv->shift(xsink, nullptr, timeout_ms, timeout);
    if (to) {
        *to = timeout;
    }
    return rv;
}

QoreValue QoreQueue::pop(ExceptionSink* xsink, int timeout_ms, bool* to) {
    bool timeout;
    QoreValue rv = priv->pop(xsink, nullptr, timeout_ms, timeout);
    if (to) {
        *to = timeout;
    }
    return rv;
}

QoreValue QoreQueue::shift(ExceptionSink* xsink, QoreObject* self, int timeout_ms, bool* to) {
    bool timeout;
    QoreValue rv = priv->shift(xsink, self, timeout_ms, timeout);
    if (to) {
        *to = timeout;
    }
    return rv;
}

QoreValue QoreQueue::pop(ExceptionSink* xsink, QoreObject* self, int timeout_ms, bool* to) {
    bool timeout;
    QoreValue rv = priv->pop(xsink, self, timeout_ms, timeout);
    if (to) {
        *to = timeout;
    }
    return rv;
}

bool QoreQueue::empty() const {
    return priv->empty();
}

size_t QoreQueue::size() const {
    return priv->size();
}

ptrdiff_t QoreQueue::getMax() const {
    return priv->getMax();
}

size_t QoreQueue::getReadWaiting() const {
    return priv->getReadWaiting();
}

size_t QoreQueue::getWriteWaiting() const {
    return priv->getWriteWaiting();
}

void QoreQueue::clear(ExceptionSink* xsink) {
    priv->clear(xsink);
}

void QoreQueue::clear(ExceptionSink* xsink, QoreObject* self) {
    priv->clear(xsink, self);
}

void QoreQueue::setError(const char* err, const QoreStringNode* desc, ExceptionSink* xsink) {
    priv->setError(err, desc, nullptr, xsink);
}

void QoreQueue::setError(const char* err, const QoreStringNode* desc, QoreObject* self, ExceptionSink* xsink) {
    priv->setError(err, desc, self, xsink);
}

void QoreQueue::clearError() {
    priv->clearError();
}

Queue::Queue(int max) : QoreQueue(max) {
}

Queue::Queue(const Queue& old) : QoreQueue(old) {
}

Queue::~Queue() {
}

Queue* Queue::queueRefSelf() const {
   ((Queue*)this)->ref();
   return (Queue*)this;
}

QoreListNode* qore_queue_private::getValuesForCheck() const {
    try {
        ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), nullptr);
        Locker al(*this);
        for (const QoreQueueNode* n = head; n; n = n->next) {
            rv->push(n->node.refSelf(), nullptr);
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_queue_check_values(AbstractPrivateData* pd) {
    Queue* q = static_cast<Queue*>(pd);
    return qore_queue_private::get(*q)->getValuesForCheck();
}
