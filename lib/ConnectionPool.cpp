/*
    ConnectionPool.cpp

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

#include <qore/Qore.h>
#include "qore/intern/ConnectionPool.h"
#include "qore/intern/QC_AbstractConnectionPool.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/SqlMutationContext.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include <algorithm>

const TypedHashDecl* hashdeclConnectionPoolOptions = nullptr;
const TypedHashDecl* hashdeclConnectionPoolStats = nullptr;

#ifdef DEBUG
namespace {
// the hook of qore_dbg_connection_pool_set_hook(): its stage, or -1, and its code
QoreNeverDestroyed<std::mutex> dbg_pool_hook_lock_storage;
std::mutex& dbg_pool_hook_lock = dbg_pool_hook_lock_storage.value;
int dbg_pool_hook_stage = -1;
ResolvedCallReferenceNode* dbg_pool_hook = nullptr;
}

void qore_dbg_connection_pool_set_hook(int stage, const ResolvedCallReferenceNode* call, ExceptionSink* xsink) {
    ResolvedCallReferenceNode* old;
    {
        std::lock_guard<std::mutex> lock(dbg_pool_hook_lock);
        old = dbg_pool_hook;
        dbg_pool_hook = call ? call->refRefSelf() : nullptr;
        dbg_pool_hook_stage = call ? stage : -1;
    }
    if (old) {
        old->deref(xsink);
    }
}

// runs the hook once if it is set for the stage; its exceptions are ignored
static void qore_dbg_connection_pool_unlocked(int stage, ExceptionSink* xsink) {
    ReferenceHolder<ResolvedCallReferenceNode> call(xsink);
    {
        std::lock_guard<std::mutex> lock(dbg_pool_hook_lock);
        if (dbg_pool_hook_stage != stage) {
            return;
        }
        call = dbg_pool_hook;
        dbg_pool_hook = nullptr;
        dbg_pool_hook_stage = -1;
    }
    call->invoke(nullptr, xsink).discard(xsink);
    xsink->clear();
}
#define QORE_DBG_CONNECTION_POOL_UNLOCKED(stage) qore_dbg_connection_pool_unlocked(stage, xsink)
#else
#define QORE_DBG_CONNECTION_POOL_UNLOCKED(stage)
#endif

ConnectionPool::ConnectionPool(QoreObject& obj, int min, int max,
    int64 timeout, int64 idle_timeout)
    : obj(obj), min_size(min), max_size(max),
      timeout_ms(timeout), idle_timeout_ms(idle_timeout) {
    obj.tRef();
}

ConnectionPool::~ConnectionPool() {
    assert(released);
    assert(!warning_callback);
    assert(!warning_arg);
}

void ConnectionPool::init(ExceptionSink* xsink) {
    for (int i = 0; i < min_size; ++i) {
        // created without the lock, as it runs Qore code
        ReferenceHolder<QoreObject> resource(createResourceImpl(xsink), xsink);
        if (*xsink) {
            return;
        }
        if (!resource) {
            xsink->raiseException("CONNECTIONPOOL-ERROR", "createResource() returned NOTHING");
            return;
        }
        // stored with the lock: another thread can read the objects of the pool (getValuesForCheck())
        AutoLocker al(this);
        size_t n = pool.size();
        pool.reserve(n + 1);
        last_released.reserve(n + 1);
        free_list.push_back(static_cast<int>(n));
        pool.push_back(resource.release());
        last_released.push_back(q_get_monotonic_us());
        ++live_count;
        if (live_count > peak_size) {
            peak_size = live_count;
        }
    }
}

QoreObject* ConnectionPool::getOwnResourceIntern(int tid) {
    auto it = tmap.find(tid);
    if (it == tmap.end()) {
        return nullptr;
    }
    ++total_acquires;
    assert(pool[it->second]);
    return pool[it->second]->objectRefSelf();
}

// the reference for the caller is taken with the lock held everywhere: another thread can delete the pool, which
// releases its resources, as soon as the lock is released (qore#9792)
QoreObject* ConnectionPool::acquire(ExceptionSink* xsink) {
    int tid = q_gettid();

    SafeLocker sl(this);
    if (!valid) {
        xsink->raiseException("CONNECTIONPOOL-ERROR", "connection pool has been shut down");
        return nullptr;
    }

    // Check if this thread already has a resource
    if (QoreObject* resource = getOwnResourceIntern(tid)) {
        sl.unlock();
        QORE_DBG_CONNECTION_POOL_UNLOCKED(QCPS_OWN);
        return resource;
    }

    // the cleanup of the pool as a thread resource runs Qore code (resetResource()), which can come back here each time
    // when the thread ends (qore#9699)
    if (qore_check_set_thread_resource(xsink)) {
        return nullptr;
    }

    int64 start_us = q_get_monotonic_us();

    while (true) {
        // Try to get a free resource (LIFO for cache warmth)
        while (!free_list.empty()) {
            int idx = free_list.back();
            free_list.pop_back();
            // Skip tombstones
            if (!pool[idx]) {
                continue;
            }
            tmap[tid] = idx;
            QoreObject* resource = getOwnResourceIntern(tid);
            sl.unlock();
            QORE_DBG_CONNECTION_POOL_UNLOCKED(QCPS_FREE);

            qore_set_owned_thread_resource(this);

            return resource;
        }

        // Try to create a new resource (if under max, including being-created resources)
        if (!max_size || live_count + creating_count < max_size) {
            ++creating_count;

            // Release lock during resource creation (may block in Qore code)
            sl.unlock();
            QoreObject* resource = createResourceImpl(xsink);
            sl.lock();
            --creating_count;
            // Signal a waiter -- creating_count decreased, so another thread may create
            if (wait_count_val > 0) {
                signal();
            }

            if (*xsink) {
                return nullptr;
            }
            if (!resource) {
                xsink->raiseException("CONNECTIONPOOL-ERROR", "createResource() returned NOTHING");
                return nullptr;
            }

            if (!valid) {
                sl.unlock();
                resource->deref(xsink);
                xsink->raiseException("CONNECTIONPOOL-ERROR",
                    "connection pool shut down during resource creation");
                return nullptr;
            }

            // Reuse a tombstone slot if available, otherwise append
            int idx = -1;
            for (int i = 0, n = (int)pool.size(); i < n; ++i) {
                if (!pool[i]) {
                    idx = i;
                    break;
                }
            }
            if (idx >= 0) {
                pool[idx] = resource;
                last_released[idx] = q_get_monotonic_us();
            } else {
                idx = (int)pool.size();
                pool.push_back(resource);
                last_released.push_back(q_get_monotonic_us());
            }
            ++live_count;
            tmap[tid] = idx;
            if (live_count > peak_size) {
                peak_size = live_count;
            }
            resource = getOwnResourceIntern(tid);
            sl.unlock();
            QORE_DBG_CONNECTION_POOL_UNLOCKED(QCPS_NEW);

            qore_set_owned_thread_resource(this);

            return resource;
        }

        // Pool exhausted -- wait for a free resource
        ++wait_count_val;
        wait_count_cond.broadcast();

        if (timeout_ms > 0) {
            int64 elapsed_us = q_get_monotonic_us() - start_us;
            int64 remaining_ms = timeout_ms - elapsed_us / 1000;
            if (remaining_ms <= 0) {
                --wait_count_val;
                wait_count_cond.broadcast();
                ++total_timeouts;
                xsink->raiseException("CONNECTIONPOOL-ERROR",
                    "timed out waiting for a free resource after " QLLD " ms "
                    "(pool size: %d, all in use)", timeout_ms, (int)pool.size());
                return nullptr;
            }
            wait(this, remaining_ms);
        } else {
            // timeout_ms == 0 means wait indefinitely
            wait(this);
        }
        --wait_count_val;
        wait_count_cond.broadcast();

        if (!valid) {
            xsink->raiseException("CONNECTIONPOOL-ERROR",
                "connection pool shut down while waiting");
            return nullptr;
        }

        // Check if wait exceeded warning threshold
        if (warning_ms > 0 && warning_callback) {
            int64 elapsed_us = q_get_monotonic_us() - start_us;
            int64 elapsed_ms = elapsed_us / 1000;
            if (elapsed_ms >= warning_ms) {
                {
                    // released before the pool is locked again: if the callback was replaced meanwhile, these are
                    // the last references, and a destructor that they run can use the pool
                    ReferenceHolder<ResolvedCallReferenceNode> cb(warning_callback->refRefSelf(), xsink);
                    ValueHolder cb_arg(warning_arg.refSelf(), xsink);
                    ReferenceHolder<QoreHashNode> stats(getStatsIntern(xsink), xsink);
                    sl.unlock();

                    // Invoke callback outside lock
                    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
                    args->push(stats.release(), xsink);
                    args->push(cb_arg.release(), xsink);
                    (*cb)->invoke(*args, xsink).discard(xsink);
                }

                if (*xsink) {
                    // Ignore callback errors
                    xsink->clear();
                }

                sl.lock();

                // the callback can have shut down or deleted the pool, after which nothing would wake this thread, or
                // have acquired a resource in this thread (qore#9792)
                if (!valid) {
                    xsink->raiseException("CONNECTIONPOOL-ERROR",
                        "connection pool shut down while waiting");
                    return nullptr;
                }
                if (QoreObject* resource = getOwnResourceIntern(tid)) {
                    return resource;
                }
            }
        }
    }
}

void ConnectionPool::release(ExceptionSink* xsink) {
    int tid = q_gettid();

    int idx;
    QoreObject* resource;
    {
        SafeLocker sl(this);
        auto it = tmap.find(tid);
        if (it == tmap.end()) {
            return;
        }
        idx = it->second;
        assert(idx >= 0 && idx < (int)pool.size());
        resource = pool[idx];
        assert(resource);
        // both are kept until the end: another thread can delete the pool as soon as the lock is released, and the code
        // called below can do so; the deletion releases the pool's resources and its weak reference to its object, which
        // is the last one when this is the cleanup of a thread that ends (qore#9792)
        resource->ref();
        obj.tRef();
        tmap.erase(it);
    }
    ON_BLOCK_EXIT_OBJ(obj, &QoreObject::tDeref);
    ReferenceHolder<QoreObject> resource_holder(resource, xsink);
    QORE_DBG_CONNECTION_POOL_UNLOCKED(QCPS_RELEASE);

    remove_thread_resource(this);

    // Reset resource outside the lock
    resetResourceImpl(resource, xsink);
    if (*xsink) {
        // Ignore reset errors
        xsink->clear();
    }

    {
        AutoLocker al(this);
        // the pool's resources are gone if it was deleted meanwhile
        if ((size_t)idx >= pool.size()) {
            return;
        }
        assert(pool[idx] == resource);
        last_released[idx] = q_get_monotonic_us();
        free_list.push_back(idx);
        if (wait_count_val > 0) {
            signal();
        }
    }
}

void ConnectionPool::cleanup(ExceptionSink* xsink) {
    release(xsink);
}

void ConnectionPool::shutdown(ExceptionSink* xsink) {
    AutoLocker al(this);
    if (!valid) {
        return;
    }
    valid = false;
    broadcast();
}

void ConnectionPool::destructor(ExceptionSink* xsink) {
    releaseAll(true, xsink);
}

void ConnectionPool::objectReleased(ExceptionSink* xsink) {
    releaseAll(false, xsink);
}

void ConnectionPool::releaseAll(bool destroy, ExceptionSink* xsink) {
    std::vector<QoreObject*> to_destroy;
    ResolvedCallReferenceNode* cb = nullptr;
    QoreValue cb_arg;

    {
        AutoLocker al(this);
        assert(!released);
        released = true;
        valid = false;
        broadcast();

        // Move pool contents under lock so woken waiters cannot access them
        to_destroy = std::move(pool);
        pool.clear();
        last_released.clear();
        free_list.clear();
        tmap.clear();

        cb = warning_callback;
        warning_callback = nullptr;
        cb_arg = warning_arg;
        warning_arg = QoreValue();
    }

    // Destroy resources outside lock — call destroyResourceImpl() first
    // to give resources a chance to close deterministically (matching
    // cleanupIdle()'s behavior), then deref to release the reference
    for (QoreObject* resource : to_destroy) {
        if (resource) {
            // a method of an object that has been deleted cannot be called
            if (destroy) {
                // destroyResource() can be Qore code: what it releases, also with an exception that it raises, is
                // deleted at once, so that a chain of pools uses the stack, whose check bounds it, and the release of
                // a chain of exceptions ends at its hard limit (qore#10306); the resource is data
                RObject::DestructorCodeHelper dch;
                destroyResourceImpl(resource, xsink);
                if (*xsink) {
                    xsink->clear();
                }
            }
            resource->deref(xsink);
        }
    }

    // Release warning callback outside lock
    if (cb) {
        cb->deref(xsink);
        cb_arg.discard(xsink);
    }

    obj.tDeref();
}

QoreHashNode* ConnectionPool::getStats(ExceptionSink* xsink) const {
    AutoLocker al(const_cast<ConnectionPool*>(this));
    return getStatsIntern(xsink);
}

QoreHashNode* ConnectionPool::getStatsIntern(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclConnectionPoolStats, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    h->setKeyValue("pool_size", live_count, xsink);
    h->setKeyValue("in_use", (int64)tmap.size(), xsink);
    h->setKeyValue("free", live_count - (int64)tmap.size(), xsink);
    h->setKeyValue("wait_count", (int64)wait_count_val, xsink);
    h->setKeyValue("peak_size", (int64)peak_size, xsink);
    h->setKeyValue("total_acquires", total_acquires, xsink);
    h->setKeyValue("total_timeouts", total_timeouts, xsink);
    return h.release();
}

int ConnectionPool::cleanupIdle(ExceptionSink* xsink) {
    if (!idle_timeout_ms) {
        return 0;
    }

    int64 cutoff_us = q_get_monotonic_us() - idle_timeout_ms * 1000;

    std::vector<QoreObject*> to_destroy;

    {
        AutoLocker al(this);
        int in_use = (int)tmap.size();
        int free_count = live_count - in_use;
        int must_keep = std::max(0, min_size - in_use);
        int removable = free_count - must_keep;
        if (removable <= 0) {
            return 0;
        }

        int removed = 0;
        std::deque<int> surviving;
        for (int idx : free_list) {
            if (!pool[idx]) {
                continue;
            }
            if (removed < removable && last_released[idx] < cutoff_us) {
                to_destroy.push_back(pool[idx]);
                pool[idx] = nullptr;
                --live_count;
                ++removed;
            } else {
                surviving.push_back(idx);
            }
        }
        free_list = std::move(surviving);
    }

    // Destroy resources outside lock
    for (QoreObject* resource : to_destroy) {
        destroyResourceImpl(resource, xsink);
        if (*xsink) {
            xsink->clear();
        }
        resource->deref(xsink);
    }

    return (int)to_destroy.size();
}

void ConnectionPool::setWarningCallback(int64 wms, ResolvedCallReferenceNode* cb,
    QoreValue arg, ExceptionSink* xsink) {
    // the values that are not kept are released after the lock, as a destructor that they run can use the pool
    ReferenceHolder<ResolvedCallReferenceNode> old_callback(cb, xsink);
    ValueHolder old_arg(arg, xsink);
    AutoLocker al(this);
    // a pool that has been shut down calls no callback, and nothing would release a new one after its deletion; the
    // callback can still be cleared (qore#9792)
    if (valid || (!cb && !arg)) {
        warning_ms = wms;
        ResolvedCallReferenceNode* prev_callback = warning_callback;
        warning_callback = old_callback.release();
        old_callback = prev_callback;
        QoreValue prev_arg = warning_arg;
        warning_arg = old_arg.release();
        old_arg = prev_arg;
    }
}

void ConnectionPool::clearWarningCallback(ExceptionSink* xsink) {
    setWarningCallback(0, nullptr, QoreValue(), xsink);
}

QoreListNode* ConnectionPool::getValuesForCheck() const {
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    // declared before the lock, so that a list that is not returned is released after the lock: the last reference to
    // a value that it holds can run a destructor
    ReferenceHolder<QoreListNode> rv(&xs);
    // the pool calls no Qore code and releases no value with its lock held, and a thread that waits for an object
    // releases it, so the lock is held only for changes of the fields
    QoreThreadLock* l = const_cast<ConnectionPool*>(this);
    if (!qore_private_data_visit_waits()) {
        if (l->trylock()) {
            qore_private_data_values_busy();
            return nullptr;
        }
    } else {
        l->lock();
    }
    ON_BLOCK_EXIT_OBJ(*l, &QoreThreadLock::unlock);
    try {
        rv = new QoreListNode(autoTypeInfo);
        for (QoreObject* resource : pool) {
            // nullptr: a slot whose object was removed
            if (resource) {
                rv->push(resource->objectRefSelf(), nullptr);
            }
        }
        if (warning_callback) {
            rv->push(warning_callback->refRefSelf(), nullptr);
        }
        if (warning_arg) {
            rv->push(warning_arg.refSelf(), nullptr);
        }
        return rv.release();
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_connection_pool_check_values(AbstractPrivateData* pd) {
    return static_cast<ConnectionPool*>(pd)->getValuesForCheck();
}

int ConnectionPool::waitForWaiters(int n, int64 timeout_ms, ExceptionSink* xsink) {
    SafeLocker sl(this);
    if (wait_count_val >= n) {
        return 0;
    }
    if (timeout_ms <= 0) {
        while (wait_count_val < n) {
            int rc = wait_count_cond.waitWithInterrupt(this, xsink);
            if (rc == QORE_COND_RESULT_INTERRUPTED) {
                return -1;
            }
        }
        return 0;
    }
    int64 deadline_us = q_get_monotonic_us() + timeout_ms * 1000;
    while (wait_count_val < n) {
        int64 remaining_us = deadline_us - q_get_monotonic_us();
        if (remaining_us <= 0) {
            return -1;
        }
        int64 remaining_ms = remaining_us / 1000;
        if (remaining_ms <= 0) {
            remaining_ms = 1;
        }
        int rc = wait_count_cond.waitWithInterrupt(this, remaining_ms, xsink);
        if (rc == QORE_COND_RESULT_INTERRUPTED) {
            return -1;
        }
        // rc == QORE_COND_RESULT_TIMEOUT or SUCCESS: loop re-checks the condition.
    }
    return 0;
}

// --- QoreConnectionPool: bridges back to Qore ---

QoreConnectionPool::QoreConnectionPool(QoreObject& obj, int min, int max,
    int64 timeout, int64 idle_timeout)
    : ConnectionPool(obj, min, max, timeout, idle_timeout) {
}

QoreObject* QoreConnectionPool::createResourceImpl(ExceptionSink* xsink) {
    QoreValue rv = obj.evalMethod("createResource", nullptr, xsink);
    if (*xsink) {
        rv.discard(xsink);
        return nullptr;
    }
    AbstractQoreNode* n = rv.takeNode();
    if (!n) {
        return nullptr;
    }
    QoreObject* resource = dynamic_cast<QoreObject*>(n);
    if (!resource) {
        n->deref(xsink);
        xsink->raiseException("CONNECTIONPOOL-ERROR",
            "createResource() did not return an object");
        return nullptr;
    }
    return resource;
}

void QoreConnectionPool::resetResourceImpl(QoreObject* resource, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(resource->objectRefSelf(), xsink);
    obj.evalMethod("resetResource", *args, xsink).discard(xsink);
}

void QoreConnectionPool::destroyResourceImpl(QoreObject* resource, ExceptionSink* xsink) {
    // at the hard cap of a runaway exception release a script destroyResource() is not run (it could raise with a new
    // pool and extend the release without end); the resource is released by its own deref in the caller either way.
    // A builtin destroyResource() runs no Qore code and is still run.
    // This guard is reached by a test: a trusted (library-module) destructor chain drives the release to the hard
    // cap with the last exception holding a connection pool, whose destroyResource() would make one release past the
    // cap; the guard skips it instead (the pool-guard case of examples/test/qore/misc/exception-release.qtest)
    if (qore_exception_release_at_hard_cap()) {
        const QoreMethod* m = obj.getClass()->findMethod("destroyResource");
        if (!m || !m->isBuiltin()) {
            return;
        }
    }
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(resource->objectRefSelf(), xsink);
    obj.evalMethod("destroyResource", *args, xsink).discard(xsink);
}
