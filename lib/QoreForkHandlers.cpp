/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreForkHandlers.cpp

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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreProgramObjectLockOps.h"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <vector>
#include <pthread.h>
#include <unistd.h>
#ifdef __GLIBC__
#include <stdio_ext.h>
#endif

DLLLOCAL const pthread_mutexattr_t* qore_recursive_mutex_attr();

namespace {
//! incremented in each child process created with fork(); see qore_fork_get_generation()
std::atomic<unsigned> qore_fork_generation{0};

//! the registered fork handlers, sorted by rank (handlers of one rank in registration order)
class QoreForkRegistry {
public:
    QoreForkRegistry();

    void add(QoreForkHandler* h) {
        LockHolder lh(m);
        auto i = std::upper_bound(handlers.begin(), handlers.end(), h->getRank(),
            [](int rank, const QoreForkHandler* e) { return rank < e->getRank(); });
        handlers.insert(i, h);
    }

    void remove(QoreForkHandler* h) noexcept {
        LockHolder lh(m);
        auto i = std::find(handlers.begin(), handlers.end(), h);
        if (i != handlers.end()) {
            handlers.erase(i);
        }
    }

    //! acquires the registry lock and prepares every handler in increasing rank order
    void prepare() noexcept {
        int rc = pthread_mutex_lock(&m);
        assert(!rc);
        (void)rc;
        for (QoreForkHandler* h : handlers) {
#ifdef DEBUG
            if (void (*hook)(const char*) = qore_fork_prepare_hook.load()) {
                hook(h->getName());
            }
#endif
            h->prepare();
        }
    }

#ifdef DEBUG
    QoreForkHandler* find(const char* name) {
        LockHolder lh(m);
        for (QoreForkHandler* h : handlers) {
            if (!strcmp(h->getName(), name)) {
                return h;
            }
        }
        return nullptr;
    }
#endif

    //! releases the handlers in decreasing rank order and then the registry lock
    void parent() noexcept {
        for (auto i = handlers.rbegin(), e = handlers.rend(); i != e; ++i) {
            (*i)->parent();
        }
        int rc = pthread_mutex_unlock(&m);
        assert(!rc);
        (void)rc;
    }

    //! re-initializes the handlers in decreasing rank order and then the registry lock (only this thread is left)
    void child() noexcept {
        qore_fork_generation.fetch_add(1, std::memory_order_relaxed);
        for (auto i = handlers.rbegin(), e = handlers.rend(); i != e; ++i) {
            (*i)->child();
        }
        // held by this thread since prepare(); a mutex held by a thread of the parent cannot be unlocked in the
        // child on every platform, so it is reset to the static initializer (see QoreThreadLock::reinitAfterFork())
        static const pthread_mutex_t unlocked = PTHREAD_MUTEX_INITIALIZER;
        m = unlocked;
        int rc = pthread_mutex_init(&m, nullptr);
        assert(!rc);
        (void)rc;
    }

private:
    //! holds the registry lock for its lifetime
    class LockHolder {
    public:
        LockHolder(pthread_mutex_t& m) : m(m) {
            int rc = pthread_mutex_lock(&m);
            assert(!rc);
            (void)rc;
        }

        ~LockHolder() {
            int rc = pthread_mutex_unlock(&m);
            assert(!rc);
            (void)rc;
        }

        LockHolder(const LockHolder&) = delete;
        LockHolder& operator=(const LockHolder&) = delete;

    private:
        pthread_mutex_t& m;
    };

    //! the registry lock (rank QFLR_REGISTRY): taken first before fork(), released last after it
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    std::vector<QoreForkHandler*> handlers;
};

//! returns the registry, which is never destroyed: handlers with static storage duration unregister themselves
//! while static objects are destroyed, in any order
QoreForkRegistry& qore_fork_registry() {
    static QoreForkRegistry* registry = new QoreForkRegistry;
    return *registry;
}

extern "C" void qore_fork_prepare() {
    qore_fork_registry().prepare();
}

extern "C" void qore_fork_parent() {
    qore_fork_registry().parent();
}

extern "C" void qore_fork_child() {
    qore_fork_registry().child();
}

QoreForkRegistry::QoreForkRegistry() {
    // the child handlers of recursive locks that do not ask for the attributes themselves (as the lazy constant lock
    // of the AOT runtime) use ma_recursive: it is initialized before the first handler can run
    (void)qore_recursive_mutex_attr();
#ifdef HAVE_FORK
    // the registry is created by the first handler, while the library's static objects are initialized; the
    // allocator has registered its fork handlers by then, so its prepare handler runs after ours (prepare handlers
    // run in the reverse order of their registration), and a thread holding one of our locks can still allocate
    // memory while our prepare handler waits for it
    int rc = pthread_atfork(qore_fork_prepare, qore_fork_parent, qore_fork_child);
    assert(!rc);
    (void)rc;
#endif
}
}

#ifdef DEBUG
std::atomic<void (*)(const char*)> qore_fork_prepare_hook{nullptr};
std::atomic<void (*)(const void*) noexcept> qore_fork_contended_hook{nullptr};

QoreForkHandler* qore_fork_find_handler(const char* name) {
    return qore_fork_registry().find(name);
}
#endif

template <typename MutexType>
static inline void qore_fork_acquire_mutex(MutexType& m) noexcept {
#ifdef DEBUG
    if (void (*hook)(const void*) noexcept = qore_fork_contended_hook.load(std::memory_order_acquire)) {
        if (!m.try_lock()) {
            hook(&m);
            m.lock();
        }
        return;
    }
#endif
    m.lock();
}

unsigned qore_fork_get_generation() {
    return qore_fork_generation.load(std::memory_order_relaxed);
}

void qore_fork_child_exit_quickly() {
    // every child process ends without exit(); see qore_fork_child_exits_quickly()
}

bool qore_fork_child_exits_quickly() {
    // exit() takes locks of the C library that a thread of the parent can have held when the process was copied, and
    // that the child cannot initialize again: no child process may call it, whatever its modules do (qore#9941)
    return qore_fork_get_generation();
}

//! the state of the lock of stdout or stderr; see QoreStdStreamLocker
struct QoreStdStreamState {
    DLLLOCAL explicit QoreStdStreamState(int fd) : fd(fd) {
    }

    DLLLOCAL FILE* getStream() const {
        return fd == STDOUT_FILENO ? stdout : stderr;
    }

#ifdef DEBUG
    //! returns how often the calling thread holds the lock through QoreStdStreamLocker
    DLLLOCAL unsigned& ownDepth() const {
        static thread_local unsigned own_depth[2] = {0, 0};
        return own_depth[fd == STDOUT_FILENO ? 0 : 1];
    }
#endif

    //! the descriptor of the stream
    const int fd;
    //! how often the thread that holds the lock of the stream has taken it through QoreStdStreamLocker; written with the
    //! lock held.  It is read in a child process, to see if a thread of the parent was using the stream
    std::atomic<unsigned> depth{0};
    //! true in a child process that got the lock held by a thread of its parent, and in the children of such a process;
    //! only the child handler sets it, while the process has one thread
    std::atomic<bool> lost{false};
    //! taken in place of the lock of the stream once it is lost
    std::recursive_mutex lost_lock;
};

namespace {
// never destroyed: text can be written while static objects are destroyed
QoreNeverDestroyed<QoreStdStreamState> stdout_state(STDOUT_FILENO);
QoreNeverDestroyed<QoreStdStreamState> stderr_state(STDERR_FILENO);

QoreStdStreamState* qore_std_stream_state(FILE* fp) {
    return fp == stdout ? &stdout_state.value : (fp == stderr ? &stderr_state.value : nullptr);
}

inline void qore_lock_stream(FILE* fp) noexcept {
#ifdef _Q_WINDOWS
    _lock_file(fp);
#else
    flockfile(fp);
#endif
}

inline void qore_unlock_stream(FILE* fp) noexcept {
#ifdef _Q_WINDOWS
    _unlock_file(fp);
#else
    funlockfile(fp);
#endif
}

//! the fork handler of the locks of stdout and stderr; see QoreStdStreamLocker
class StdStreamsForkHandler : public QoreForkHandler {
public:
    StdStreamsForkHandler() : QoreForkHandler(QFLR_STD_STREAMS, "std_streams") {
    }

    void prepare() noexcept override {
        // the locks are not acquired: a thread can hold one while it waits for the reader of a pipe, and one that
        // flushes all streams holds the C library's lock of the list of streams, which fork() takes after this
        // handler, while it waits for the lock of a stream
    }

    void parent() noexcept override {
    }

    void child() noexcept override {
#ifndef _Q_WINDOWS
        for (QoreStdStreamState* s : {&stdout_state.value, &stderr_state.value}) {
            // fork() must not be called with a QoreStdStreamLocker: no code of the library does, so that a count that
            // is not 0 always belongs to another thread
#ifdef DEBUG
            assert(!s->ownDepth());
#endif
            if (s->lost.load(std::memory_order_relaxed)) {
                // the parent is a child that lost the stream: the lock can be held by another thread of it
                new (&s->lost_lock) std::recursive_mutex();
                continue;
            }
            FILE* fp = s->getStream();
            // this is the only thread of the process: a lock that is not free belongs to a thread of the parent, or was
            // taken by other code in this thread before fork(), under the thread ID that it had there
            if (ftrylockfile(fp)) {
                s->lost.store(true, std::memory_order_relaxed);
            } else {
#ifdef __GLIBC__
                // the C library has created the lock again, so that it is always free here; the buffer of a stream that
                // another thread was writing has text that the parent writes: without this, the child wrote it again.
                // __fpurge() takes no lock; std::cout and std::cerr write through these buffers and have none of their
                // own.  A stream that no thread was writing through the library keeps its text, which both processes
                // then write, as after any fork()
                if (s->depth.load(std::memory_order_relaxed)) {
                    __fpurge(fp);
                }
#endif
                funlockfile(fp);
            }
            s->depth.store(0, std::memory_order_relaxed);
        }
#endif
    }
};

// never destroyed, like the state that it handles (qore#8458)
QoreNeverDestroyed<StdStreamsForkHandler> std_streams_fork_handler;
}

QoreStdStreamLocker::QoreStdStreamLocker(FILE* fp) noexcept : fp(fp), state(qore_std_stream_state(fp)) {
    if (state && state->lost.load(std::memory_order_relaxed)) {
        state->lost_lock.lock();
#ifdef DEBUG
        ++state->ownDepth();
#endif
        lost = true;
        return;
    }
    qore_lock_stream(fp);
    if (state) {
#ifdef DEBUG
        ++state->ownDepth();
#endif
        state->depth.store(state->depth.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        // a copy of the process that has a change of the stream made after this has the count as well
        std::atomic_thread_fence(std::memory_order_release);
    }
}

QoreStdStreamLocker::~QoreStdStreamLocker() {
#ifdef DEBUG
    if (state) {
        --state->ownDepth();
    }
#endif
    if (lost) {
        state->lost_lock.unlock();
        return;
    }
    if (state) {
        state->depth.store(state->depth.load(std::memory_order_relaxed) - 1, std::memory_order_release);
    }
    qore_unlock_stream(fp);
}

int QoreStdStreamLocker::getDescriptor() const {
    assert(lost);
    return state->fd;
}

void QoreStdStreamLocker::writeLost(const char* buf, size_t len) const noexcept {
    assert(lost);
#ifndef _Q_WINDOWS
    while (len) {
        ssize_t rc = ::write(state->fd, buf, len);
        if (rc > 0) {
            buf += rc;
            len -= static_cast<size_t>(rc);
        } else if (!rc || errno != EINTR) {
            break;
        }
    }
#endif
}

void qore_stdio_flush(FILE* fp) noexcept {
    QoreStdStreamLocker lock(fp);
    if (!lock.isLost()) {
        fflush(fp);
    }
}

void qore_flush_streams_at_exit() {
#ifdef __GLIBC__
    // the C library initializes the lock of every stream again in a child process
    fflush(nullptr);
#else
    if (!qore_fork_get_generation()) {
        fflush(nullptr);
        return;
    }
    // musl and macOS do not initialize the locks of streams again in a child process, so fflush(nullptr) would wait
    // forever for a stream that another thread of the parent was using when the process was copied.  Such a stream is
    // left out: its buffer has the data of the parent, in any state.  The lock of a stream that is not lost can be
    // held by another thread of the child, which this function does not wait for either
    for (QoreStdStreamState* s : {&stdout_state.value, &stderr_state.value}) {
        FILE* f = s->getStream();
        if (!s->lost.load(std::memory_order_relaxed) && !ftrylockfile(f)) {
            fflush(f);
            funlockfile(f);
        }
    }
#endif
}

void qore_fork_child_quick_exit(int rc) {
    // a JIT compile left running in LLVM at exit would use LLVM's static objects while exit() destroys them; so would
    // threads still using a library left allocated for handed-over work or for a foreign call (qore#7239, qore#7340).
    if (qore_fork_child_exits_quickly() || qore_jit_exit_quickly() || qore_cleanup_left_library()) {
        // no atexit() handler and no static destructor runs; the buffered output of the standard I/O streams is
        // written, as exit() would
        qore_flush_streams_at_exit();
        _exit(rc);
    }
}

QoreForkHandler::QoreForkHandler(int rank, const char* name) : rank(rank), name(name) {
    qore_fork_registry().add(this);
}

QoreForkHandler::~QoreForkHandler() {
    qore_fork_registry().remove(this);
}

// the ranks that modules use are the library's
static_assert(static_cast<int>(QFR_MODULE_RESET) == static_cast<int>(QFLR_MODULE_RESET), "rank mismatch");
static_assert(static_cast<int>(QFR_MODULE_CANCELLABLE) == static_cast<int>(QFLR_MODULE_CANCELLABLE),
    "rank mismatch");
static_assert(static_cast<int>(QFR_MODULE_LEAF) == static_cast<int>(QFLR_LEAF), "rank mismatch");

//! the fork handlers that a module registered with qore_register_fork_handler()
struct QoreForkHandlerRegistration : public QoreForkHandler {
    DLLLOCAL QoreForkHandlerRegistration(int rank, const char* name, q_fork_handler_t prepare_handler,
            q_fork_handler_t parent_handler, q_fork_handler_t child_handler, void* arg)
            : QoreForkHandler(rank, name), prepare_handler(prepare_handler), parent_handler(parent_handler),
            child_handler(child_handler), arg(arg) {
    }

    DLLLOCAL void prepare() noexcept override {
        if (prepare_handler) {
            prepare_handler(arg);
        }
    }

    DLLLOCAL void parent() noexcept override {
        if (parent_handler) {
            parent_handler(arg);
        }
    }

    DLLLOCAL void child() noexcept override {
        if (child_handler) {
            child_handler(arg);
        }
    }

    q_fork_handler_t prepare_handler;
    q_fork_handler_t parent_handler;
    q_fork_handler_t child_handler;
    void* arg;
};

QoreForkHandlerRegistration* qore_register_fork_handler(int rank, const char* name, q_fork_handler_t prepare,
        q_fork_handler_t parent, q_fork_handler_t child, void* arg) {
    // the registry itself has the lowest rank
    assert(rank > QFLR_REGISTRY);
    assert(name);
    try {
        return new QoreForkHandlerRegistration(rank, name, prepare, parent, child, arg);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void qore_unregister_fork_handler(QoreForkHandlerRegistration* reg) {
    delete reg;
}

namespace {
//! the locks that qore_fork_prepare_thread_lock() acquired in the forking thread for the current fork()
/** Only the forking thread uses it, with the registry lock held from the prepare handlers to the parent or the child
    handlers
*/
std::vector<void*>& qore_fork_prepared_thread_locks() {
    // never destroyed: fork() can be called while static objects are destroyed
    static std::vector<void*>* v = new std::vector<void*>;
    return *v;
}

//! removes \a lock from the locks acquired by qore_fork_prepare_thread_lock(); returns true if it was there
bool qore_fork_take_prepared_thread_lock(void* lock) {
    std::vector<void*>& v = qore_fork_prepared_thread_locks();
    for (std::vector<void*>::iterator i = v.begin(), e = v.end(); i != e; ++i) {
        if (*i == lock) {
            v.erase(i);
            return true;
        }
    }
    return false;
}
}

void qore_fork_prepare_thread_lock(void* lock) {
    static_cast<QoreThreadLock*>(lock)->lock();
    // reserved in advance would be better, but a prepare handler cannot fail: without memory, the child initializes
    // the lock again instead of releasing it
    try {
        qore_fork_prepared_thread_locks().push_back(lock);
    } catch (const std::bad_alloc&) {
    }
}

void qore_fork_parent_thread_lock(void* lock) {
    qore_fork_take_prepared_thread_lock(lock);
    static_cast<QoreThreadLock*>(lock)->unlock();
}

void qore_fork_child_thread_lock(void* lock) {
    // a lock that qore_fork_prepare_thread_lock() acquired in this thread is released, so that the release is seen (by
    // ThreadSanitizer, which otherwise considers it held for the rest of the child's life; issue #6817), as
    // QoreForkThreadLock::child() does; one that a prepare handler did not acquire here can be held by a thread that
    // does not exist in the child, and is initialized again
    if (qore_fork_take_prepared_thread_lock(lock)) {
        static_cast<QoreThreadLock*>(lock)->unlock();
        return;
    }
    static_cast<QoreThreadLock*>(lock)->reinitAfterFork();
}

void qore_fork_reinit_recursive_thread_lock(QoreRecursiveThreadLock& lock) {
    lock.reinitAfterFork(qore_recursive_mutex_attr());
}

void QoreForkThreadLock::prepare() noexcept {
    if (mode == QFLM_ACQUIRE) {
        l.lock();
        acquired = true;
    } else if (mode == QFLM_TRY) {
        acquired = !l.trylock();
    }
}

void QoreForkThreadLock::parent() noexcept {
    if (acquired) {
        acquired = false;
        l.unlock();
    }
}

void QoreForkThreadLock::child() noexcept {
    // the waiters are gone with their threads
    for (QoreCondition* c : conds) {
        qore_condition_ops(c).reinitAfterFork();
    }
    // a lock that this thread acquired in prepare() is released, so that the release is seen (by ThreadSanitizer,
    // which otherwise considers it held for the rest of the child's life, and reports a lock order inversion for any
    // lock that the child takes after it which was taken before it in the parent); a recursive or error-checking lock
    // cannot be released in the child on glibc (its owner is the parent's thread ID), and a lock that was not acquired
    // here can be held by a thread that does not exist in the child: they are initialized again
    if (acquired && !recursive && !attr) {
        acquired = false;
        l.unlock();
        return;
    }
    acquired = false;
    l.reinitAfterFork(recursive ? qore_recursive_mutex_attr() : attr);
}

void QoreForkRWLock::prepare() noexcept {
    // a QoreRWLock cannot be tried exclusively without waiting for its readers, so QFLM_TRY is treated as
    // QFLM_RESET
    if (mode == QFLM_ACQUIRE) {
        l.wrlock();
    }
}

void QoreForkRWLock::parent() noexcept {
    if (mode == QFLM_ACQUIRE) {
        l.unlock();
    }
}

void QoreForkRWLock::child() noexcept {
    qore_rwlock_ops(l).reinitAfterFork();
}

void QoreForkStdMutex::prepare() noexcept {
    if (mode == QFLM_ACQUIRE) {
        qore_fork_acquire_mutex(m);
        acquired = true;
    } else if (mode == QFLM_TRY) {
        acquired = m.try_lock();
    }
}

void QoreForkStdMutex::parent() noexcept {
    if (acquired) {
        acquired = false;
        m.unlock();
    }
}

void QoreForkStdMutex::child() noexcept {
    // the waiters are gone with their threads: the objects are created again in place; the old ones are not
    // destroyed, since destroying a condition variable waits for its waiters
    for (std::condition_variable* c : conds) {
        new (c) std::condition_variable();
    }
    // a mutex that this thread acquired in prepare() is released, so that the release is seen (by ThreadSanitizer,
    // which otherwise considers it held for the rest of the child's life, and reports a lock order inversion for any
    // lock that the child takes after it which was taken before it in the parent); one that was not acquired here can
    // be held by a thread that does not exist in the child, and is created again
    if (acquired) {
        acquired = false;
        m.unlock();
        return;
    }
    new (&m) std::mutex();
}

void QoreForkSharedMutex::prepare() noexcept {
    qore_fork_acquire_mutex(m);
}

void QoreForkSharedMutex::parent() noexcept {
    m.unlock();
}

void QoreForkSharedMutex::child() noexcept {
    // released first, so that the release is seen (by ThreadSanitizer; see QoreForkStdMutex::child()); then created
    // again: threads of the parent that waited for a read lock when the process was copied are counted in the lock, and
    // the release gives it to them (glibc), so that a writer of the child would wait for them for ever
    m.unlock();
    new (&m) std::shared_mutex();
}

void QoreForkCounter::prepare() noexcept {
    qore_counter_ops(c).lockForFork();
}

void QoreForkCounter::parent() noexcept {
    qore_counter_ops(c).unlockForFork();
}

void QoreForkCounter::child() noexcept {
    // held by this thread since prepare(): released, as QoreForkThreadLock::child() releases its lock
    qore_counter_ops(c).releaseAfterFork();
}

namespace {
//! One lock per cache line, so that objects hashed to different stripes do not share one
struct alignas(64) CacheStripe {
    std::mutex m;
};

//! the number of stripes of the locks of the per-object caches of generics; a power of two
constexpr size_t CacheStripeCount = 64;

//! the locks of the caches of generics that belong to one object each; see qore_cache_stripe_lock()
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<CacheStripe[CacheStripeCount]> cache_stripes_storage;
CacheStripe (&cache_stripes)[CacheStripeCount] = cache_stripes_storage.value;

//! the fork handler of the cache stripes, which are leaf locks never held together (see QoreForkHandlers.h)
class CacheStripesForkHandler : public QoreForkHandler {
public:
    CacheStripesForkHandler() : QoreForkHandler(QFLR_CACHE_STRIPES, "cache_stripes") {
    }

    void prepare() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (CacheStripe& s : cache_stripes) {
                qore_fork_acquire_mutex(s.m);
            }
        }
    }

    void parent() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (size_t i = CacheStripeCount; i; --i) {
                cache_stripes[i - 1].m.unlock();
            }
        }
    }

    void child() noexcept override {
        // a stripe that this thread acquired in prepare() is released first, so that the release is seen (by
        // ThreadSanitizer); then every stripe is created again, as one that another thread held is held forever
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (size_t i = CacheStripeCount; i; --i) {
                cache_stripes[i - 1].m.unlock();
            }
        }
        for (CacheStripe& s : cache_stripes) {
            new (&s.m) std::mutex();
        }
    }
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<CacheStripesForkHandler> cache_stripes_fork_handler;
}

std::mutex& qore_cache_stripe_lock(const void* obj) {
    // the low bits only reflect the allocation granularity
    return cache_stripes[(reinterpret_cast<uintptr_t>(obj) >> 6) % CacheStripeCount].m;
}

namespace {
//! the lock of the writes through weak references; see qore_weak_write_lock()
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreWeakWriteLock> weak_write_lock_storage;

//! the fork handler of the lock, which is held while a container is changed: it is only created again in the child (see
//! QFLR_WEAK_WRITE)
class WeakWriteForkHandler : public QoreForkHandler {
public:
    WeakWriteForkHandler() : QoreForkHandler(QFLR_WEAK_WRITE, "weak_write_lock") {
    }

    void prepare() noexcept override {
    }

    void parent() noexcept override {
    }

    void child() noexcept override {
        // a lock that another thread held is held forever in the child, which has no such thread
        new (&weak_write_lock_storage.value) QoreWeakWriteLock();
    }
};

// never destroyed, like the lock that it handles (qore#8458)
QoreNeverDestroyed<WeakWriteForkHandler> weak_write_fork_handler;

//! the number of times that QoreWeakWriteLock::lock() tries the lock before the thread sleeps
constexpr int WeakWriteLockTries = 100;
}

//! lets the processor know that the thread waits in a loop
static inline void weak_write_lock_pause() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#endif
}

void QoreWeakWriteLock::lock() {
    for (int i = 0; i < WeakWriteLockTries; ++i) {
        if (m.try_lock()) {
            return;
        }
        for (int j = 0; j < 8; ++j) {
            weak_write_lock_pause();
        }
    }
    m.lock();
}

QoreWeakWriteLock& qore_weak_write_lock() {
    return weak_write_lock_storage.value;
}

#ifdef DEBUG
std::mutex* qore_cache_stripe_dbg_lock(size_t i) {
    return i < CacheStripeCount ? &cache_stripes[i].m : nullptr;
}
#endif
