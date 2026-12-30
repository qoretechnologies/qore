/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreQueueIntern.h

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

#ifndef _QORE_QOREQUEUEINTERN_H

#define _QORE_QOREQUEUEINTERN_H

#include <qore/Qore.h>
#include <qore/AbstractPrivateData.h>
#include <qore/QoreQueue.h>
#include "qore/intern/QoreConsumeHook.h"
#include "qore/intern/QoreSandboxMemory.h"
#include <qore/QoreThreadLock.h>
#include <qore/QoreCondition.h>

#include <atomic>
#ifdef DEBUG
#include <functional>
#endif
#include <string>

// see QoreForkHandlers.h
DLLLOCAL unsigned qore_fork_get_generation();

class qore_object_private;
class QoreStoredValueCheck;
class RSetHelper;

class QoreQueueNode {
public:
    QoreValue node{};
    QoreQueueNode* prev,
                    * next;
    // true if the value is counted in the queue's scan count (see qore_queue_private::scan_count); only values
    // added through the Queue class are counted, so only those can be uncounted when they are taken
    bool scan_counted = false;
    //! what the memory of this entry is charged to in the sandbox memory accounting, or nullptr; the bytes charged keep
    //! it alive
    QoreSandboxCharge* const sb;

    //! Creates the entry and charges it
    /** Each entry has its own charge, unlike the storage of a list: threads of different sandboxes and of the host use
        one queue, and none of them pays for the entries of the others.  The call that adds the entry pays, or if the
        thread has no memory limit (as the host's and the library's), the call that created the queue.

        @param n the value; the reference is taken
        @param p the previous entry
        @param nx the next entry
        @param owner the charge of the call that created the queue, or nullptr
    */
    DLLLOCAL QoreQueueNode(QoreValue n, QoreQueueNode* p, QoreQueueNode* nx, QoreSandboxCharge* owner)
            : node(n), prev(p), next(nx), sb(qore_sb_mem.charge ? qore_sb_mem.charge : owner) {
        if (sb) {
            qore_sb_charge(sb, sizeof(QoreQueueNode));
        }
    }

    DLLLOCAL ~QoreQueueNode() {
#ifdef DEBUG
        assert(!node);
#endif
        if (sb) {
            // can delete the charge
            qore_sb_release(sb, sizeof(QoreQueueNode));
        }
    }

    DLLLOCAL QoreQueueNode(const QoreQueueNode&) = delete;
    DLLLOCAL QoreQueueNode& operator=(const QoreQueueNode&) = delete;

    DLLLOCAL void del(ExceptionSink* xsink) {
        node.discard(xsink);

#ifdef DEBUG
        node = QoreValue();
#endif
        delete this;
    }

    DLLLOCAL QoreValue takeAndDel() {
        QoreValue rv = node;
#ifdef DEBUG
        node = QoreValue();
#endif
        delete this;
        return rv;
    }
};

#define QW_DEL     -1
#define QW_TIMEOUT -2
#define QW_ERROR   -3

class qore_queue_private {
    friend class qore_object_private;

private:
    enum queue_status_e { Queue_Deleted = -1 };

    mutable QoreThreadLock l;
    QoreCondition read_cond,   // read Condition variable
                    write_cond;  // write Condition variable
    QoreQueueNode* head,
                    * tail;
    //! the charge of the sandbox call that created the queue, with a reference, or nullptr (see QoreQueueNode)
    QoreSandboxCharge* const sb_owner = getOwnerCharge();
    //! told about the values taken from the queue and those dropped with it, if set; see QoreConsumeHook
    std::shared_ptr<QoreConsumeHook> consume_hook;
    //! told when the queue has room after tryPush() found it full, and when it is deleted or set to an error state
    std::vector<std::shared_ptr<QoreQueueRoomListener>> room_listeners;
    //! set when tryPush() found the queue full, or armRoomBelow() found it at its count: the next value taken tells the
    //! room listeners (if fewer than room_below values are left, when set)
    bool room_wanted = false;
    //! the count below which the room listeners are told, if armRoomBelow() set room_wanted; 0 for the maximum
    size_t room_below = 0;
    std::string err;
    QoreStringNode* desc;
    //! the ID of the sandboxed Program whose code set the error (0 if not known), if \a err_sandboxed (qore#7139)
    qore_program_id_t err_pgm_id = 0;
    //! true if code that is sandboxed or acts for sandboxed code set the error: its exception is raised marked
    bool err_sandboxed = false;
    //! true if trusted code set the error: it is raised with that origin (qore#9181)
    bool err_host_origin = false;
    // len, read_waiting and write_waiting are only written with the lock held, but size(), empty(),
    // getReadWaiting() and getWriteWaiting() read them without the lock, so they are atomic; these readers only
    // report a snapshot of the counter and no other data is published through it, so relaxed ordering is
    // sufficient everywhere: the lock orders the writers and every reader that takes the lock
    std::atomic<int> len;   // the number of elements currently in the queue (or -1 for deleted)
    int max;   // the maximum size of the queue (or -1 for unlimited); set only when the queue is created
    std::atomic<unsigned> read_waiting,   // number of threads waiting on reads
                write_waiting;  // number of threads waiting on writes

    //! the process in which the waiting threads were counted (see qore_fork_get_generation())
    /** The threads that wait in a parent process do not exist in a child of fork(), and the thread that calls fork()
        waits for no queue then, so counts of another process are of no thread of this one (qore#9941).  Written last by
        the first use of the queue in this process (see enter()), and read without the lock like the counts
    */
    std::atomic<unsigned> waiting_generation{qore_fork_get_generation()};

    // issue #3101: maintain a count of all scanable objects in the queue
    /* While the count is not zero, the Queue object's private data scan count includes the queue, so the collector
       scans the queue's values.  The object's count is changed under the queue's lock, in the same critical section
       as the transition of this count that requires it: changed after the lock is released, a take could decrement
       it before the push that made this count non-zero has incremented it, and the object would not be scanned
       while the queue holds values.  This orders the queue's lock before the object's rlck, which is safe because
       rlck is a leaf lock: no code acquires a queue lock while holding it, and the collector only ever tries the
       queue's lock (see scanMembers()).
    */
    int scan_count = 0;

    //! The object whose private data scan count includes the queue; set while scan_count is not 0
    /** Values are counted only when they are added through the Queue object, but they can be taken, and the queue
        cleared, through the public C++ API, which has the queue and not its object; the queue keeps the object so
        that these uncount it too.  Held with a weak reference, which keeps the object allocated but not alive; the
        reference is released after the queue's lock (see ScanHolderRelease).
    */
    qore_object_private* scan_holder = nullptr;

    //! Makes the queue one of this process; called before each time that the lock is taken (see Locker)
    /** In a child process created with fork(), a thread of the parent that held the lock at the moment of fork() does not
        exist, so the lock would never be free.  No thread of this process can hold it before the first one comes here
    */
    DLLLOCAL void enter() const {
        if (waiting_generation.load(std::memory_order_acquire) != qore_fork_get_generation()) [[unlikely]] {
            const_cast<qore_queue_private*>(this)->renew();
        }
    }

    //! The first use of the queue in a child process created with fork(): drops the threads that waited for it
    /** If a thread of the parent held the lock, the queue can be half changed.  It is then given up without being read:
        its values are not released, and the queue is empty and in an error state, which has no description
        (raiseErrorIntern()) and which clearError() ends

        @return true if the queue was given up
    */
    DLLLOCAL bool renew();

    //! Holds the queue's lock, which is taken only in this way or by scanMembers()
    class Locker : public SafeLocker {
    public:
        DLLLOCAL explicit Locker(const qore_queue_private& q) : SafeLocker(prepare(q)) {
        }

    private:
        DLLLOCAL static QoreThreadLock* prepare(const qore_queue_private& q) {
            q.enter();
            return &q.l;
        }
    };

    DLLLOCAL int waitReadIntern(ExceptionSink *xsink, int timeout_ms);
    DLLLOCAL int waitWriteIntern(ExceptionSink *xsink, int timeout_ms, const QoreWaitDeadline& deadline);

    //! Waits until a value can be stored, and checks it if the object of the queue is registered
    /** Called with the lock held; returns with the lock held if it returns 0

        @param sl the lock, which is released while the value is checked
        @param check the check of the value, or nullptr if the caller stores a value that needs none

        @return 0 if the value can be stored; otherwise it cannot, and \a to is true if the wait timed out
    */
    DLLLOCAL int waitToStoreIntern(SafeLocker& sl, ExceptionSink* xsink, int timeout_ms, bool& to,
            QoreStoredValueCheck* check);

    //! Returns the charge of the current sandbox call with a memory limit with a new reference, or nullptr
    DLLLOCAL static QoreSandboxCharge* getOwnerCharge() {
        QoreSandboxCharge* rv = qore_sb_mem.charge;
        if (rv) {
            rv->ref();
        }
        return rv;
    }

    DLLLOCAL void pushNode(QoreValue v);
    DLLLOCAL void pushIntern(QoreValue v);
    DLLLOCAL void insertIntern(QoreValue v);

    //! Releases the values of the nodes taken from the queue when it goes out of scope
    /** Declared before the queue's lock is taken, so that the values are released after the lock (see
        design/dgc.md, "Pattern B for modules: `AbstractScannablePrivateData`"): releasing a value can run a
        destructor that uses the queue, and a recursive-set scan on the same thread tries the lock (scanMembers()).
    */
    class NodeListRelease {
    public:
        DLLLOCAL NodeListRelease(ExceptionSink* xsink) : xsink(xsink) {
        }
        DLLLOCAL NodeListRelease(const NodeListRelease&) = delete;
        DLLLOCAL NodeListRelease& operator=(const NodeListRelease&) = delete;

        DLLLOCAL ~NodeListRelease();

        //! the first node of the list taken from the queue, or nullptr
        QoreQueueNode* head = nullptr;

    private:
        ExceptionSink* xsink;
    };

    //! Takes every node from the queue, whose values \a release releases after the lock; called with the lock held
    DLLLOCAL void takeAllIntern(NodeListRelease& release);

    //! Releases the weak reference to a scan holder when it goes out of scope
    /** Declared before the queue's lock is taken, so that the reference is released after the lock: the last weak
        reference frees the object.
    */
    class ScanHolderRelease {
    public:
        DLLLOCAL ScanHolderRelease() = default;
        DLLLOCAL ScanHolderRelease(const ScanHolderRelease&) = delete;
        DLLLOCAL ScanHolderRelease& operator=(const ScanHolderRelease&) = delete;

        DLLLOCAL ~ScanHolderRelease();

        qore_object_private* obj = nullptr;
    };

    // records that values the queue may have reported to a scan are given up; called with the lock held
    DLLLOCAL void markRemovedIntern();

    // adds a value to the scan count; called with the lock held
    DLLLOCAL void countIntern(QoreObject& self);

    // removes a counted value from the scan count; called with the lock held
    DLLLOCAL void uncountIntern(ScanHolderRelease& release);

    // removes all values from the scan count; called with the lock held
    DLLLOCAL void uncountAllIntern(ScanHolderRelease& release);

    // releases the scan holder once the scan count is 0; called with the lock held
    DLLLOCAL void releaseScanHolderIntern(ScanHolderRelease& release);

    // the following helpers must be called with the lock held
    DLLLOCAL int getLenIntern() const {
        return len.load(std::memory_order_relaxed);
    }

    DLLLOCAL void setLenIntern(int new_len) {
        len.store(new_len, std::memory_order_relaxed);
    }

    // a plain load and store, as the lock excludes other writers
    DLLLOCAL void addLenIntern(int delta) {
        setLenIntern(getLenIntern() + delta);
    }

    //! Counts the current thread as waiting; called with the lock held
    DLLLOCAL void incWaitingIntern(std::atomic<unsigned>& waiting) {
        assert(waiting_generation.load(std::memory_order_relaxed) == qore_fork_get_generation());
        waiting.store(waiting.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    }

    //! Ends the count of the current thread, which waited in this process; called with the lock held
    DLLLOCAL static void decWaitingIntern(std::atomic<unsigned>& waiting) {
        unsigned current = waiting.load(std::memory_order_relaxed);
        assert(current);
        waiting.store(current - 1, std::memory_order_relaxed);
    }

    //! Returns the number of threads of this process that are counted
    DLLLOCAL unsigned getWaitingCount(const std::atomic<unsigned>& waiting) const {
        return waiting_generation.load(std::memory_order_acquire) == qore_fork_get_generation()
            ? waiting.load(std::memory_order_relaxed)
            : 0;
    }

    DLLLOCAL unsigned getReadWaitingIntern() const {
        return getWaitingCount(read_waiting);
    }

    DLLLOCAL unsigned getWriteWaitingIntern() const {
        return getWaitingCount(write_waiting);
    }

    //! Wakes the writers that can store a value now; called with the lock held after entries became free
    /** @param entries the number of entries that became free: one writer is woken for each, as a writer that is woken
        for an entry that another one takes only waits again
    */
    DLLLOCAL void signalWritersIntern(int entries) {
        for (int i = QORE_MIN(entries, static_cast<int>(getWriteWaitingIntern())); i > 0; --i) {
            write_cond.signal();
        }
    }

    // called in the lock; returns -1 if not possible (cannot write to the queue) or 0 of OK
    DLLLOCAL int checkWriteIntern(ExceptionSink* xsink, bool always_error = false);

public:
    DLLLOCAL qore_queue_private(int n_max = -1) : head(0), tail(0), desc(0), len(0), max(n_max), read_waiting(0), write_waiting(0) {
        assert(max);
        //printd(5, "qore_queue_private::qore_queue_private() this: %p max: %d\n", this, max);
    }

    DLLLOCAL qore_queue_private(const qore_queue_private &orig) : head(0), tail(0), desc(0), len(0), max(orig.max), read_waiting(0), write_waiting(0) {
        // the error is copied with the lock held, too: another thread can set or clear it
        Locker al(orig);
        err = orig.err;
        desc = orig.desc ? orig.desc->stringRefSelf() : nullptr;
        err_pgm_id = orig.err_pgm_id;
        err_sandboxed = orig.err_sandboxed;
        err_host_origin = orig.err_host_origin;
        if (orig.getLenIntern() == Queue_Deleted) {
            return;
        }

        QoreQueueNode* w = orig.head;
        while (w) {
            pushIntern(w->node.refSelf());
            w = w->next;
        }

        //printd(5, "qore_queue_private::qore_queue_private() this=%p head=%p tail=%p waiting=%d len=%d\n", this, head, tail, waiting, len);
    }

    // queues should not be deleted when other threads might
    // be accessing them
    DLLLOCAL ~qore_queue_private() {
        // the lock must not be destroyed while a thread that does not exist in this process holds it
        enter();
        //QORE_TRACE("qore_queue_private::~qore_queue_private()");
        //printd(5, "qore_queue_private::~qore_queue_private() this=%p head=%p tail=%p len=%d\n", this, head, tail, len);
        assert(!head);
        assert(!tail);
        assert(getLenIntern() == Queue_Deleted || !getLenIntern());
        assert(!desc);
        assert(!scan_holder);
        if (sb_owner) {
            sb_owner->deref();
        }
    }

    // push at the end of the queue and take the reference - can only be used when len == -1; the reference is
    // released if the queue is deleted or in an error state
    DLLLOCAL void pushAndTakeRef(QoreValue n);

    //! Sets the hook that is told about the values taken from the queue, and those dropped with it
    /** See QoreConsumeHook for the lock order; values already in the queue are reported when they are taken.
    */
    DLLLOCAL void setConsumeHook(std::shared_ptr<QoreConsumeHook> hook);

    //! Returns the queue's item consume hook, which is created if the queue has none
    DLLLOCAL std::shared_ptr<QueueItemConsumeHook> getItemConsumeHook();

    //! Pushes without waiting; see QoreQueue::tryPush()
    DLLLOCAL QoreQueue::TryPushResult tryPush(ExceptionSink* xsink, QoreValue n, bool ignore_max);

    DLLLOCAL void addRoomListener(std::shared_ptr<QoreQueueRoomListener> listener);

    //! Returns true if the queue holds fewer than @p limit values; otherwise its room listeners are told when it does
    /** The check and the request are made under the lock, so a value taken after the check is not missed.  For a
        producer that bounds the values waiting in a queue without a maximum (a WebSocket frame state on an HTTP/2 or
        HTTP/3 server stream).
    */
    DLLLOCAL bool armRoomBelow(size_t limit);
    DLLLOCAL void removeRoomListener(const QoreQueueRoomListener* listener);

    //! Tells the room listeners, after the lock, that the queue has room if a tryPush() found it full; called with
    //! the lock held after values were taken
    DLLLOCAL void roomIntern(QoreQueueRoomNotifier& rn) {
        if (room_wanted && !room_listeners.empty()
                && (!room_below || getLenIntern() < 0 || static_cast<size_t>(getLenIntern()) < room_below)) {
            room_wanted = false;
            room_below = 0;
            rn.set(room_listeners);
        }
    }

    //! Tells all room listeners, after the lock, that the queue no longer takes values; called with the lock held
    DLLLOCAL void roomClosedIntern(QoreQueueRoomNotifier& rn) {
        room_wanted = false;
        room_below = 0;
        if (!room_listeners.empty()) {
            rn.set(room_listeners);
        }
    }

    //! Tells the item consume hook, if any, that a value it may know was not queued (issue #5820)
    /** Called without the lock and before the value is released, so that its address is not reused meanwhile; the
        data reported with the value counts as consumed.
    */
    DLLLOCAL void forgetRefusedItem(const AbstractQoreNode* node);

    //! Forgets a value that is not queued when it goes out of scope; declared after the value's holder
    class RefusedItemGuard {
    public:
        DLLLOCAL RefusedItemGuard(qore_queue_private& q, const QoreValue& v) : q(q), node(v.getInternalNode()) {
        }

        DLLLOCAL ~RefusedItemGuard() {
            if (node) {
                q.forgetRefusedItem(node);
            }
        }

        //! The value was queued
        DLLLOCAL void queued() {
            node = nullptr;
        }

    private:
        qore_queue_private& q;
        const AbstractQoreNode* node;
    };

    //! Reports the values of the queue to the consume hook, when the lock is released; called with the lock held
    DLLLOCAL void measureAllIntern(QoreConsumeNotifier& cn);

    //! Counts the values of the queue that can be part of a cycle, with the given object as the queue's object
    /** Called for a copy made by Queue::copy() before the copy is given to its object: the copy constructor has no
        object to count the values with.
    */
    DLLLOCAL void countValues(QoreObject& self);

    //! push at the end of the queue
    /** @param check the check of the value for the methods of the Queue class (see QoreStoredValueCheck); nullptr
        for a value that the library stores
    */
    DLLLOCAL void push(ExceptionSink* xsink, QoreObject* self, QoreValue n, int timeout_ms, bool& to,
            QoreStoredValueCheck* check = nullptr);

    //! insert at the beginning of the queue; see push()
    DLLLOCAL void insert(ExceptionSink* xsink, QoreObject* self, QoreValue n, int timeout_ms, bool& to,
            QoreStoredValueCheck* check = nullptr);

    DLLLOCAL QoreValue shift(ExceptionSink* xsink, QoreObject* self, int timeout_ms, bool& to);
    DLLLOCAL QoreValue pop(ExceptionSink* xsink, QoreObject* self, int timeout_ms, bool& to);

    // returns a snapshot of the queue's state; does not take the lock
    DLLLOCAL bool empty() const {
        return !len.load(std::memory_order_relaxed);
    }

    // returns a snapshot of the queue's size; does not take the lock
    DLLLOCAL int size() const {
        return len.load(std::memory_order_relaxed);
    }

    DLLLOCAL int getMax() const {
        return max;
    }

    // returns a snapshot of the number of threads waiting to read; does not take the lock
    DLLLOCAL unsigned getReadWaiting() const {
        return getWaitingCount(read_waiting);
    }

    // returns a snapshot of the number of threads waiting to write; does not take the lock
    DLLLOCAL unsigned getWriteWaiting() const {
        return getWaitingCount(write_waiting);
    }

    DLLLOCAL void clear(ExceptionSink* xsink, QoreObject* self = nullptr);
    DLLLOCAL void destructor(ExceptionSink* xsink);

    DLLLOCAL void setError(const char* err, const QoreStringNode* desc, QoreObject* self, ExceptionSink* xsink);

    //! raises the error set with setError(), marked if code that is sandboxed or acts for sandboxed code set it
    //! (qore#7139); the lock must be held
    DLLLOCAL void raiseErrorIntern(ExceptionSink* xsink);

    DLLLOCAL void clearError();

    DLLLOCAL bool scanMembers(RObject& obj, RSetHelper& rsh);

    DLLLOCAL static void destructor(QoreQueue& q, ExceptionSink* xsink) {
        q.priv->destructor(xsink);
    }

#ifdef DEBUG
    //! runs \a f with the queue's lock held; with \a changing, the queue looks as if a thread were changing it
    /** see dbg_call_while_internal_lock_held()
    */
    DLLLOCAL void dbgHold(bool changing, const std::function<void ()>& f);
#endif

    //! Makes the child copy of an output queue safe to release (qore#9418).
    DLLLOCAL void fixupOutputAfterFork();

    DLLLOCAL static qore_queue_private* get(QoreQueue& q) {
        return q.priv;
    }

    //! returns a new list of the values in the queue, referenced, or nullptr for lack of memory (qore#7745)
    /** Taken under the queue's lock, which no thread holds while it runs code of its own
    */
    DLLLOCAL QoreListNode* getValuesForCheck() const;

    //! appends a reference to each value in the queue to \a vals, which the caller must release (qore#7693)
    /** The vector's capacity is reserved first, so that no value is referenced that cannot be stored
    */
    DLLLOCAL void copyValues(std::vector<QoreValue>& vals) const {
        Locker al(*this);
        int n = len.load(std::memory_order_relaxed);
        if (n <= 0) {
            return;
        }
        vals.reserve(vals.size() + n);
        for (QoreQueueNode* i = head; i; i = i->next) {
            vals.push_back(i->node.refSelf());
        }
    }
};

//! The private data of a Queue object: wakes the waiting threads also if the destructor of the object is not run
/** Queue is a type of the public API and keeps its layout, so what it does for an object whose destructor is not run
    (its constructor or its \c copy() failed, for example) is here.

    @see AbstractDestructorPrivateData
*/
class QoreObjectQueue final : public Queue, public AbstractDestructorPrivateData {
public:
    DLLLOCAL explicit QoreObjectQueue(int max = -1) : Queue(max) {
    }

    DLLLOCAL explicit QoreObjectQueue(const Queue& old) : Queue(old) {
    }

    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        qore_queue_private::destructor(*this, xsink);
    }
};

//! the values that the private data of a Queue holds, for the value-aware registration checks (qore#7745)
DLLLOCAL QoreListNode* qore_queue_check_values(AbstractPrivateData* pd);

#endif // _QORE_QOREQUEUEINTERN_H
