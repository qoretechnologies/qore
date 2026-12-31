/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ConnectionPool.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_CONNECTIONPOOL_H
#define _QORE_INTERN_CONNECTIONPOOL_H

#include <qore/Qore.h>
#include <qore/QoreCondition.h>
#include <qore/QoreThreadLock.h>
#include <qore/AbstractThreadResource.h>

#include <vector>
#include <unordered_map>
#include <deque>

//! Generic connection pool with per-thread allocation (C++ implementation)
/** Follows the DatasourcePool pattern: inherits AbstractThreadResource directly
    so the pool object IS the thread resource registered via set_thread_resource().
    The QPP class does NOT use vparent=AbstractThreadResource; ATR is internal.
*/
class ConnectionPool : public AbstractThreadResource, public AbstractDestructorPrivateData, public QoreCondition,
        public QoreThreadLock {
protected:
    QoreObject& obj;

    std::vector<QoreObject*> pool;        //!< resource pool slots (nullptr = tombstone)
    std::vector<int64> last_released;     //!< timestamps parallel to pool
    std::unordered_map<int, int> tmap;    //!< thread ID -> pool slot index
    std::deque<int> free_list;            //!< available slot indices (LIFO)

    int live_count = 0;
    int creating_count = 0;
    int min_size;
    int max_size;
    int64 peak_size = 0;
    int wait_count_val = 0;
    //! Signaled when wait_count_val increases or decreases — distinct from the
    //! resource-available signal on the inherited condvar so observers (tests,
    //! admin tools) waiting on wait_count_val don't compete with acquire() waiters.
    QoreCondition wait_count_cond;
    int64 total_acquires = 0;
    int64 total_timeouts = 0;
    int64 timeout_ms;
    int64 idle_timeout_ms;
    bool valid = true;
    //! the resources, the callback and the weak reference to the object have been released, or are being released
    bool released = false;

    ResolvedCallReferenceNode* warning_callback = nullptr;
    QoreValue warning_arg;
    int64 warning_ms = 0;

    //! Creates a new resource (calls back into Qore)
    virtual QoreObject* createResourceImpl(ExceptionSink* xsink) = 0;

    //! Resets a resource (calls back into Qore)
    virtual void resetResourceImpl(QoreObject* resource, ExceptionSink* xsink) = 0;

    //! Destroys a resource (calls back into Qore)
    virtual void destroyResourceImpl(QoreObject* resource, ExceptionSink* xsink) = 0;

    //! Returns the resource that the thread has, with a reference for the caller, or nullptr (called under lock)
    DLLLOCAL QoreObject* getOwnResourceIntern(int tid);

    //! Releases the resources, the warning callback and the weak reference to the object
    /** @param destroy calls destroyResource() for each resource, which must be possible: the object is not deleted yet
        @param xsink the exception sink
    */
    DLLLOCAL void releaseAll(bool destroy, ExceptionSink* xsink);

    //! Returns stats snapshot (must be called under lock)
    DLLLOCAL QoreHashNode* getStatsIntern(ExceptionSink* xsink) const;

public:
    DLLLOCAL ConnectionPool(QoreObject& obj, int min, int max, int64 timeout,
        int64 idle_timeout);
    DLLLOCAL virtual ~ConnectionPool();

    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            delete this;
        }
    }

    //! AbstractThreadResource::cleanup() — called when thread exits without release
    DLLLOCAL virtual void cleanup(ExceptionSink* xsink) override;

    //! Pre-creates minimum resources (call after setPrivate in QPP constructor)
    DLLLOCAL void init(ExceptionSink* xsink);

    //! Acquires a resource for the current thread
    DLLLOCAL QoreObject* acquire(ExceptionSink* xsink);

    //! Releases the current thread's resource
    DLLLOCAL void release(ExceptionSink* xsink);

    //! Shuts down the pool
    DLLLOCAL void shutdown(ExceptionSink* xsink);

    //! Destructor cleanup
    DLLLOCAL void destructor(ExceptionSink* xsink);

    //! Destructor cleanup of an object whose destructor is not run (its constructor failed, for example)
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override;

    //! Returns pool statistics
    DLLLOCAL QoreHashNode* getStats(ExceptionSink* xsink) const;

    //! Removes idle free resources above minimum
    DLLLOCAL int cleanupIdle(ExceptionSink* xsink);

    //! Sets a warning callback for long wait times
    DLLLOCAL void setWarningCallback(int64 wms, ResolvedCallReferenceNode* cb, QoreValue arg,
        ExceptionSink* xsink);

    //! Clears the warning callback
    DLLLOCAL void clearWarningCallback(ExceptionSink* xsink);

    //! Returns the objects of the pool, the warning callback and its argument for a registration check (qore#9868)
    /** @return a list, or nullptr if the values cannot be read now
    */
    DLLLOCAL QoreListNode* getValuesForCheck() const;

    //! Blocks until \a n threads are blocked in acquire(), or the timeout elapses.
    /** Used by tests and admin tools as a deterministic synchronization point: the
        background thread that is about to call acquire() races with whatever the
        caller wants to do next, and polling getStats().wait_count is fragile.
        Returns 0 when wait_count_val >= n.  Returns -1 on timeout.  Raises an
        exception (and returns -1) on sandbox interrupt.

        @param n the minimum wait_count_val to wait for
        @param timeout_ms the maximum time to wait in milliseconds; <= 0 means wait
            indefinitely
        @param xsink the exception sink
    */
    DLLLOCAL int waitForWaiters(int n, int64 timeout_ms, ExceptionSink* xsink);
};

//! Qore-bridging ConnectionPool subclass that dispatches virtual calls to Qore methods
class QoreConnectionPool : public ConnectionPool {
protected:
    DLLLOCAL virtual QoreObject* createResourceImpl(ExceptionSink* xsink) override;
    DLLLOCAL virtual void resetResourceImpl(QoreObject* resource, ExceptionSink* xsink) override;
    DLLLOCAL virtual void destroyResourceImpl(QoreObject* resource, ExceptionSink* xsink) override;

public:
    DLLLOCAL QoreConnectionPool(QoreObject& obj, int min, int max, int64 timeout,
        int64 idle_timeout);
};

//! Returns the values that a connection pool holds for a registration check; see ConnectionPool::getValuesForCheck()
DLLLOCAL QoreListNode* qore_connection_pool_check_values(AbstractPrivateData* pd);

#ifdef DEBUG
//! The places where a connection pool has just released its lock; see qore_dbg_connection_pool_set_hook()
enum qore_connection_pool_stage_e {
    QCPS_OWN = 0,       //!< acquire(): the thread has a resource already
    QCPS_FREE = 1,      //!< acquire(): a free resource
    QCPS_NEW = 2,       //!< acquire(): a new resource
    QCPS_RELEASE = 3,   //!< release(): before the resource is reset
};

//! Makes the next connection pool that reaches the stage call the code there, without its lock (qore#9792)
/** What the code does to the pool stands for what another thread can do at this place.  -1 or no code removes the hook
*/
DLLLOCAL void qore_dbg_connection_pool_set_hook(int stage, const ResolvedCallReferenceNode* call,
    ExceptionSink* xsink);
#endif

#endif
