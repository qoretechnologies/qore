/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    DatasourcePool.h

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

#ifndef _QORUS_DATASOURCE_POOL_H

#define _QORUS_DATASOURCE_POOL_H

#include <qore/Datasource.h>
#include <qore/QoreThreadLock.h>
#include <qore/QoreCondition.h>
#include <qore/QoreString.h>
#include <qore/AbstractThreadResource.h>

#include "qore/intern/DatasourceStatementHelper.h"
#include "qore/intern/QoreSQLStatement.h"
#include "qore/intern/SqlMutationContext.h"
#include "qore/intern/DbiForkRegistry.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreDsConnectionName.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/qore_ds_private.h"

#include <map>
#include <deque>
#include <memory>
#include <string>
#include <vector>

class qore_ds_option_setter;
class ManagedDatasource;

typedef std::map<int, int> thread_use_t;   // for marking a datasource in use
typedef std::deque<int> free_list_t;       // for the free list

// class holding datasource configuration params
class DatasourceConfig {
protected:
    DBIDriver* driver;

    std::string user,
        pass,
        db,
        encoding,
        host;

    int port;

    //! the code that created the pool: the setter of the options of every connection of the pool (qore#5741)
    /** Connections are created on the thread that first needs one, by any code that uses the pool, so the options of
        a connection are recorded as set by the code that configured the pool, not by the code that grows it; a copy of
        the pool keeps it.  Immutable, so it is shared by copies without a lock.

        Declared before \c opts, so that it is created before the reference to the options is taken
    */
    std::shared_ptr<const qore_ds_option_setter> opt_setter;
    //! the creators of the pool, which are the creators of each of its connections (qore#6142)
    /** The code that created the pool, and for a copy also the code that copied it.  Connections are judged by them,
        not by the code that grows the pool; immutable, so it is shared by the connections without a lock.

        Declared before \c opts, so that it is created before the reference to the options is taken
    */
    std::shared_ptr<const std::vector<std::shared_ptr<const qore_ds_option_setter>>> creators;
    //! the setter of each connection value, or nullptr if it is \c opt_setter (qore#8320)
    /** Set for a pool made from a datasource (Datasource::newPool()), whose values have setters of their own
    */
    qore_ds_setter_t param_setters[QDCP_COUNT];
    //! the setter of each option, if it is not \c opt_setter (qore#8320); see \c param_setters
    /** Also the code that removed or disabled an option of the datasource, which is not in \c opts
    */
    qore_ds_option_setter_map_t opt_setters;
    // options
    QoreHashNode* opts;
    // event queue
    Queue* q;
    // Queue argument
    QoreValue arg{};
    // mutation observer context shared by every connection in the pool; nullptr = unmonitored.  Created with values_m
    // held, also by the registration walk of the pool, which holds no other lock of it (qore#6948), so read
    // atomically by the code that holds the pool lock only
    std::atomic<SqlMutationContext*> mctx{nullptr};

public:
    //! creates the configuration of a pool; the calling code is recorded as the setter of the options
    /** With \a source, the creator is recorded for the choice of the code of \a source (qore#8320)
    */
    DLLLOCAL DatasourceConfig(DBIDriver* n_driver, const char* n_user, const char* n_pass, const char* n_db,
                                const char* n_encoding, const char* n_host, int n_port,
                                const QoreHashNode* n_opts, Queue* n_q, QoreValue n_arg,
                                const qore_ds_option_setter* source = nullptr);

    //! copies the configuration of a pool for a copy of the pool, which \a copier makes (qore#6142)
    /** The creators of the copy are \a copier and the creators of \a old; the setter of the values and options stays
        the code that configured \a old; the event queue of \a old is not kept (qore#9059); the copy gets its mutation
        context from the pool that copies it (setMutationContext(); qore#9040)
    */
    DLLLOCAL DatasourceConfig(const DatasourceConfig& old, const std::shared_ptr<const qore_ds_option_setter>& copier);

    //! creates the configuration of a pool from the copy snapshot of a datasource (qore#8320)
    /** The values, the options and the code that set each of them, and the creators (the copier and the creators of
        the datasource) are those of \a snap, which is taken; the first creator of the original that is not a copier is
        the fallback setter (\c opt_setter)
    */
    DLLLOCAL DatasourceConfig(DBIDriver* n_driver, qore_ds_copy_snapshot&& snap);

    //! a copy must name the code that makes it
    DatasourceConfig(const DatasourceConfig& old) = delete;

    //! returns a new datasource with the configuration of the pool, which \a copier makes (qore#8320)
    /** The creators of the datasource are \a copier and the creators of the pool, and its values and options keep
        their setters, as for a connection of the pool; it has no event queue

        @return the new datasource, or nullptr if an exception was raised
    */
    DLLLOCAL ManagedDatasource* newDatasource(const qore_ds_setter_t& copier, ExceptionSink* xsink) const;

    //! returns the setter of the connection value \a p
    DLLLOCAL const qore_ds_setter_t& getValueSetter(qore_ds_conn_param p) const {
        return param_setters[p] ? param_setters[p] : opt_setter;
    }

    //! returns the setter of the option \a name
    DLLLOCAL const qore_ds_setter_t& getOptionSetter(const char* name) const {
        qore_ds_option_setter_map_t::const_iterator i = opt_setters.find(name);
        return i != opt_setters.end() && i->second ? i->second : opt_setter;
    }

    DLLLOCAL ~DatasourceConfig() {
        assert(!q);
        assert(!arg);
        assert(!opts);
        assert(!mctx);
    }

    //! Releases the configuration; may be called more than once
    /** An explicit delete of a pool releases it in the destructor, and the last reference to the pool's private
        data - which a thread still inside a pool method can hold - releases it again, so every member is cleared
        once released.
    */
    DLLLOCAL void del(ExceptionSink* xsink) {
        visited_values v;
        takeVisitedValues(v);
        v.del(xsink);
    }

    //! the values of the configuration that the private-data visitor of the pool reads under its values_m (qore#6948)
    struct visited_values {
        Queue* q = nullptr;
        QoreValue arg;
        QoreHashNode* opts = nullptr;
        SqlMutationContext* mctx = nullptr;

        DLLLOCAL void del(ExceptionSink* xsink) {
            if (q) {
                q->deref(xsink);
                q = nullptr;
            }
            arg.discard(xsink);
            arg = QoreValue();
            if (opts) {
                opts->deref(xsink);
                opts = nullptr;
            }
            if (mctx) {
                mctx->deref(xsink);
                mctx = nullptr;
            }
        }
    };

    //! takes the values that the visitor reads without releasing them (qore#6948)
    /** The pool calls it under values_m and releases the values after it, as the visitor reads them under values_m
        only, and releasing a value can run Qore code
    */
    DLLLOCAL void takeVisitedValues(visited_values& v) {
        v.q = q;
        q = nullptr;
        v.arg = arg;
        arg = QoreValue();
        v.opts = opts;
        opts = nullptr;
        v.mctx = mctx.exchange(nullptr, std::memory_order_acq_rel);
    }

    // the first connection (opened in the DatasourcePool constructor) is passed with an xsink obj
    // because invalid options can cause an exception to be thrown
    DLLLOCAL Datasource* get(DatasourceStatementHelper* dsh, ExceptionSink* xsink) const;

    //! returns the description of the connections of the pool for messages
    /** The user name, the password and the database name are masked (see q_ds_append_masked()); the driver name, the
        host and the port are shown (qore#6961).  Immutable, so it is read without a lock; the values in use of a
        connection belong to the thread that holds it (qore#6142)
    */
    DLLLOCAL QoreString getMaskedDesc() const;

    DLLLOCAL void setQueue(Queue* n_q, QoreValue n_arg, ExceptionSink* xsink) {
        if (q)
            q->deref(xsink);
        q = n_q;
        arg.discard(xsink);
        arg = n_arg;
    }

    //! swaps q/arg without releasing the old values (caller releases them outside values_m; qore#6948, #8061)
    DLLLOCAL void swapQueue(Queue* n_q, QoreValue n_arg, Queue*& old_q, QoreValue& old_arg) {
        old_q = q;
        old_arg = arg;
        q = n_q;
        arg = n_arg;
    }

    //! returns the mutation context, creating it if necessary; the config keeps the reference
    /** New connections created from this config inherit the context, which is what makes an
        observer registered on the pool apply to connections opened later, and what keeps a
        per-thread declaration valid across connection allocation and release
    */
    /** Called with values_m of the pool held; also by the registration walk of the pool (qore#6948), which gives a
        registered pool a context in which it is recorded, so that a context shared or inherited later by a copy is
        one that its registration reads; DatasourcePool::getOrCreateMutationContext() shares it with the connections

        @throw std::bad_alloc if the context cannot be allocated
    */
    DLLLOCAL SqlMutationContext* getOrCreateMutationContext() {
        SqlMutationContext* ctx = mctx.load(std::memory_order_acquire);
        if (!ctx) {
            ctx = new SqlMutationContext;
            mctx.store(ctx, std::memory_order_release);
        }
        return ctx;
    }

    DLLLOCAL SqlMutationContext* getMutationContext() const {
        return mctx.load(std::memory_order_acquire);
    }

    DLLLOCAL bool appendValuesForCheck(QoreListNode& rv, ExceptionSink* xsink) const;

    //! sets the mutation context of a configuration that has none, before its first connection is created; takes the
    //! reference passed (qore#9040)
    DLLLOCAL void setMutationContext(SqlMutationContext* ctx) {
        assert(!getMutationContext());
        mctx.store(ctx, std::memory_order_release);
    }
};

class DatasourcePool : public AbstractThreadResource, public AbstractDestructorPrivateData, public QoreCondition,
        public QoreThreadLock, public DatasourceStatementHelper, public QoreDbiForkObject {
    friend class DatasourcePoolActionHelper;
protected:
    //! the connections of the pool; the first \c cmax are created, and the destructor deletes them
    /** Has room for \c capacity connections: \c min when the pool is created, and grown with the connections that
        the pool opens up to \c max (see reserveStorage()), so that a pool with a large maximum does not allocate it
        up front (qore#8328).  Replaced when it grows, so it is read with the pool lock held, or when no other thread
        can use the pool; the first connection, which never changes, is \c first_ds.

        Owned by the pool, so that it is freed if the constructor fails before the pool is created
    */
    std::unique_ptr<Datasource*[]> pool;
    //! the TID of the thread holding each connection, or 0 if the connection is free; room for \c capacity
    /** Kept beside tmap and free_list in an array of integers, so that it is consistent in a child process created
        with fork() while a thread of the parent was changing them; see forkCheckUnlocked() and reserveStorage()
    */
    std::unique_ptr<int[]> tid_list;
    //! sentinel in tid_list[] while the idle reaper is closing a connection outside the pool lock (qore#9913)
    static constexpr int REAPER_TID = -1;

    //! per-connection allocation transaction IDs, parallel to \c pool and \c tid_list; protected by the pool lock
    std::unique_ptr<int64[]> tx_id_list;
    //! monotonic timestamp (us) when each free connection was last released; allocated only when idle_timeout_ms > 0
    std::unique_ptr<int64[]> last_released_us;
    //! monotonic counter for per-allocation transaction IDs (0 means no allocation); protected by the pool lock
    int64 next_tx_id = 0;
    //! leaf lock protecting visitor-read fields (warning_callback, callback_arg, config q/arg/mctx) so
    //! getValuesForCheck() never blocks on or deadlocks with the main pool lock (qore#6948, #8061)
    mutable QoreThreadLock values_m;
    //! the first connection of the pool, opened by init(); nullptr if it could not be opened
    /** Never changes once the pool is created, so it is read without the pool lock, unlike \c pool, which is
        replaced when it grows
    */
    Datasource* first_ds = nullptr;
    //! the pool index of the connection that each thread holds, by TID; protected by the pool lock
    /** A child process created with fork() gives up the inherited map without any operation on it; mutable, as an
        inherited map is given up when it is first read; see QoreDbiForkContainer
    */
    mutable QoreDbiForkContainer<thread_use_t> tmap;
    //! the indexes of the free connections; protected by the pool lock
    /** A child process created with fork() gives up the inherited list without any operation on it; see
        QoreDbiForkContainer
    */
    QoreDbiForkContainer<free_list_t> free_list;

    unsigned min,
        max,
        cmax,                      // current max
        capacity,                  // the connections that pool and tid_list have room for
        wait_count,
        wait_max,
        tl_warning_ms;

#ifdef DEBUG
    //! signalled with the pool lock held when a thread starts to wait for a free connection; see dbgWaitForWaiters()
    QoreCondition dbg_waiter_cond;
    //! signalled on idle-reaper state changes for event-driven tests (qore#9913)
    QoreCondition dbg_idle_cond;
    //! microseconds added to the measured time of the next wait for a free connection; see dbgAddNextWait()
    int64 dbg_next_wait_us = 0;
    //! number of connections closed by idle timeout (debug tests only)
    int64 dbg_idle_closed = 0;
    //! if true, the next growth of the storage of the connections fails with std::bad_alloc; see
    //! dbgFailNextStorageGrowth()
    bool dbg_fail_storage_growth = false;
    //! 1: pause inside unlocked close window until cleared; 2: pause until destructor sets reaper_stop
    int dbg_pause_idle_close = 0;
    //! true while the idle reaper is paused in its unlocked close window
    bool dbg_idle_closing = false;
    //! if true, starting the idle reaper thread fails to exercise the lazy fallback
    bool dbg_fail_reaper_start = false;
    //! recorded by the idle reaper thread to verify it runs with no Program and no SandboxManager
    bool dbg_reaper_no_program = false;
    bool dbg_reaper_no_sandbox = false;
#endif

    const int64 idle_timeout_ms;
    QoreCondition idle_cond;
    QoreCondition idle_done_cond;
    bool reaper_running = false;
    bool reaper_stop = false;
    unsigned fallback_closing = 0;

    int64 tl_timeout_ms,
        stats_reqs,
        stats_hits
        ;

    ResolvedCallReferenceNode* warning_callback;
    QoreValue callback_arg{};

    DatasourceConfig config;
    //! the name of the connection that the pool was created for, set once (qore#7016)
    QoreDsConnectionName connection_name;

    //! the pool in the failed commits of the threads, which its connections share (qore#9799)
    const qore_ds_identity_t identity = std::make_shared<const char>('\0');

    bool valid;
    //! true once the mutation context of the configuration is shared with the connections of the pool, with the pool
    //! lock held (getOrCreateMutationContext()); the registration walk creates the context without sharing it
    //! (qore#6948)
    bool mctx_shared = false;

    //! the fork generation of the process that the pool's connections belong to; see forkCheckUnlocked()
    unsigned fork_generation = qore_fork_get_generation();
    //! the TID of the thread whose next action that uses a connection raises \c DATASOURCE-FORK-ERROR, or 0
    /** In a child process created with fork(): the forking thread held a connection in a transaction in the parent,
        which an action without a connection gave up (see QoreDbiForkCheck::Defer)
    */
    int fork_lost_tx_tid = 0;

    //! gives up the connections of the parent process in a child created with fork(); the pool lock must be held
    /** The connections belong to the process that opened them (see qore_ds_private::abandon()), and the threads that
        held connections in the parent do not exist in this process, unless one of them is the forking thread: every
        connection is given up without calling the driver and made free again, and the allocation containers, which a
        thread of the parent can have been changing when the process was copied, are replaced without being
        traversed.  Connections are opened again when they are needed.

        A transaction that the current thread held a connection for in the parent cannot be continued: the action
        that would continue it raises \c DATASOURCE-FORK-ERROR.

        @param mode Raise for an action that uses a connection, Defer for one that does not (the error is raised by
        the next action of the thread that does; \a xsink can be nullptr), Discard when the pool is closed or
        destroyed
        @param remove_resource if true, the thread resource that the forking thread registered for its connection in
        the parent is removed (false when it is being run as the thread resource)

        @return 0 if nothing was given up, 1 if the connections of the parent were given up, -1 if an exception was
        raised (they were given up as well)
    */
    DLLLOCAL int forkCheckUnlocked(ExceptionSink* xsink, QoreDbiForkCheck mode, bool remove_resource = true);

    //! gives up the connections of the parent process in a child created with fork(); takes the pool lock
    DLLLOCAL int forkCheck(ExceptionSink* xsink, QoreDbiForkCheck mode, bool remove_resource = true) {
        AutoLocker al(static_cast<QoreThreadLock*>(this));
        return forkCheckUnlocked(xsink, mode, remove_resource);
    }

#ifdef DEBUG
    QoreThreadLocalStorage<QoreString> thread_local_storage;
    void addSQL(const char* cmd, const QoreString* sql);
    void resetSQL();
#endif

    //! returns the pool-wide mutation context, creating and fanning it out if necessary
    /** must be called with the pool lock held
    */
    DLLLOCAL SqlMutationContext* getOrCreateMutationContext();

    //! holds the lock of a pool while it is copied; see the copy constructor
    class CopyLock {
    public:
        DLLLOCAL explicit CopyLock(const DatasourcePool& p)
                : lck(static_cast<QoreThreadLock*>(const_cast<DatasourcePool*>(&p))) {
            lck->lock();
        }

        DLLLOCAL ~CopyLock() {
            unlock();
        }

        CopyLock(const CopyLock&) = delete;
        CopyLock& operator=(const CopyLock&) = delete;

        //! releases the lock early
        DLLLOCAL void unlock() {
            if (lck) {
                lck->unlock();
                lck = nullptr;
            }
        }

    private:
        QoreThreadLock* lck;
    };

    //! copies the pool with the lock of the pool that is copied held, which the caller acquires with \a lock
    /** With \a mn and \a mx not 0 (newPool()), the copy has those limits instead of those of \a old, and it keeps
        no warning callback of \a old: a pool of the code that makes it, whose mutation context inherits that of \a old
        (the observer of \a old observes it as well, but it is not changed through it); with \a mx 0 (copy()), it keeps
        the warning callback and shares the mutation context of \a old, as it keeps the owner of \a old; the mutation
        context of \a old is created first, so that an observer that is registered later applies as well (qore#9040);
        no copy keeps the event queue of \a old (qore#8320, qore#9059)
    */
    DLLLOCAL DatasourcePool(const DatasourcePool& old, const std::shared_ptr<const qore_ds_option_setter>& copier,
            CopyLock&& lock, ExceptionSink* xsink, unsigned mn = 0, unsigned mx = 0);

    //! copies a pool for the code \a copier, which is recorded before the lock of \a old is taken (qore#6142)
    DLLLOCAL DatasourcePool(const DatasourcePool& old, const std::shared_ptr<const qore_ds_option_setter>& copier,
            ExceptionSink* xsink);

    //! makes room in \c pool and \c tid_list for \a n connections (\c cmax < \a n <= \c max)
    /** The pool lock must be held, or no other thread can use the pool.  The arrays are replaced with larger ones; an
        allocation that fails throws std::bad_alloc and leaves them unchanged
    */
    DLLLOCAL void reserveStorage(unsigned n);

    DLLLOCAL Datasource* getAllocatedDS();
    //! returns the connection allocated to the current thread, or nullptr if it holds none
    DLLLOCAL Datasource* findAllocatedDS();
    //! closes all connections of the pool; called when the last reference to the pool is released
    DLLLOCAL void closeConnections(ExceptionSink* xsink);
    DLLLOCAL Datasource* getDSIntern(bool& new_ds, int64& wait_total, ExceptionSink* xsink);
    DLLLOCAL Datasource* getDS(bool& new_ds, ExceptionSink* xsink);
    //! releases the connection that the calling thread holds; the thread must hold one
    DLLLOCAL void freeDS(ExceptionSink* xsink);
    //! slow path of freeDS() when idle_timeout_ms > 0 (qore#9913)
    DLLLOCAL void freeDSIdle(int tid, ExceptionSink* xsink);
    //! places \a idx back on free_list with MRU order and starts/falls back the idle reaper if needed (lock held)
    DLLLOCAL void freeDSIdleLocked(int idx, SafeLocker& sl);
    //! returns effective open count (in-use + free open) and sets \a has_closable if any free non-first slot is open
    DLLLOCAL unsigned countOpenLocked(bool& has_closable);
    //! pops expired excess open connections off free_list and marks them REAPER_TID (lock held), capturing each
    //! Datasource* while locked so concurrent reserveStorage() cannot invalidate pool[]; returns earliest remaining
    //! idle release timestamp (0 if none)
    DLLLOCAL int64 collectExpiredIdleLocked(std::vector<std::pair<int, Datasource*>>& to_close);
    //! closes slots collected by collectExpiredIdleLocked() outside the lock and returns them closed to free_list
    DLLLOCAL void closeIdleSlotsUnlocked(const std::vector<std::pair<int, Datasource*>>& to_close, SafeLocker& sl,
            bool is_fallback);
    //! starts the on-demand idle reaper thread, or falls back to lazy close if q_start_thread() fails (lock held)
    DLLLOCAL void startOrFallbackIdleReaperLocked(SafeLocker& sl);
    //! signals the idle reaper to stop and waits until it and any in-flight fallback close finish (lock held)
    DLLLOCAL void stopIdleReaperLocked(SafeLocker& sl);
    //! acquires the pool lock and stops the idle reaper
    DLLLOCAL void stopIdleReaper();
    DLLLOCAL static void idleReaperEntry(ExceptionSink* xsink, void* arg);
    DLLLOCAL void idleReaperLoop();
    //! releases the connection \a ds (any connection if \a ds is null) if the calling thread still holds it, and does nothing if it does not
    /** A connection is released by the call that allocated it, and also by a call that recovery code makes while that
        call runs (ex: from a mutation observer, with the connection lost), so that the call that allocated it must not
        release it again (qore#8226)
    */
    DLLLOCAL void freeDSIfHeld(Datasource* ds, ExceptionSink* xsink);
    //! ends a DatasourcePoolActionHelper action if this thread still holds \a ds, checking ownership and release
    //! conditions under one lock acquisition (qore#8226)
    DLLLOCAL void endActionIfHeld(Datasource* ds, char cmd, bool new_ds, bool hold, ExceptionSink* xsink);
    // share the code for exec() and execRaw()
    DLLLOCAL QoreValue exec_internal(bool doBind, const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL int checkWait(int64 warn_total, ExceptionSink* xsink);
    DLLLOCAL void init(ExceptionSink* xsink);

public:
#ifdef DEBUG
    QoreString* getAndResetSQL();
#endif

    // 1 <= mn <= mx; init() raises DATASOURCEPOOL-CONSTRUCTOR-ERROR otherwise
    DLLLOCAL DatasourcePool(ExceptionSink* xsink, DBIDriver* ndsl, const char* user, const char* pass, const char* db, const char* charset, const char* hostname, unsigned mn, unsigned mx, int port = 0, const QoreHashNode* opts = 0, Queue* q = nullptr, QoreValue a = QoreValue(),
            const qore_ds_option_setter* source = nullptr, int64 idle_ms = 0);
    DLLLOCAL DatasourcePool(const DatasourcePool& old, ExceptionSink* xsink);

    //! creates a pool with the limits \a mn and \a mx from the copy snapshot of a datasource (Datasource::newPool(),
    //! qore#8320)
    /** The mutation context of the pool inherits \a mctx, the context of the datasource (qore#9040)
    */
    DLLLOCAL DatasourcePool(ExceptionSink* xsink, DBIDriver* ndsl, qore_ds_copy_snapshot&& snap, unsigned mn,
            unsigned mx, SqlMutationContext* mctx);

    //! returns a new pool with the configuration of this pool and the limits \a mn and \a mx, which the calling code
    //! makes as a copier (qore#8320)
    DLLLOCAL DatasourcePool* newPool(unsigned mn, unsigned mx, ExceptionSink* xsink) const;

    //! returns a new datasource with the configuration of this pool, which the calling code makes as a copier
    //! (qore#8320); nullptr if an exception was raised
    DLLLOCAL ManagedDatasource* newDatasource(ExceptionSink* xsink) const;

    DLLLOCAL virtual ~DatasourcePool();

    //! initializes the pool lock and its condition again in a child process created with fork(); see
    //! QoreDbiForkObject
    DLLLOCAL virtual void forkChild() noexcept override {
        // the waiters are threads of the parent; the connections they held are given up when the pool is next used
        // (see forkCheckUnlocked())
        qore_condition_ops(static_cast<QoreCondition*>(this)).reinitAfterFork();
        qore_condition_ops(&idle_cond).reinitAfterFork();
        qore_condition_ops(&idle_done_cond).reinitAfterFork();
        reaper_running = false;
        reaper_stop = false;
        fallback_closing = 0;
#ifdef DEBUG
        // a thread of the parent can wait on it in dbgWaitForWaiters()
        qore_condition_ops(&dbg_waiter_cond).reinitAfterFork();
        qore_condition_ops(&dbg_idle_cond).reinitAfterFork();
        // set for a wait of a thread of the parent
        dbg_next_wait_us = 0;
        dbg_idle_closed = 0;
        dbg_pause_idle_close = 0;
        dbg_idle_closing = false;
        dbg_fail_reaper_start = false;
        dbg_reaper_no_program = false;
        dbg_reaper_no_sandbox = false;
#endif
        QoreThreadLock::reinitAfterFork();
        wait_count = 0;
        // a thread of the parent can have been changing them: they are given up when the pool is next used
        tmap.markInherited();
        free_list.markInherited();
    }

#ifdef DEBUG
    //! for tests: the pool index of the connection that each thread holds; see QoreDbiForkContainer
    DLLLOCAL QoreDbiForkContainer<thread_use_t>& dbgThreadMap() {
        return tmap;
    }

    //! for tests: the indexes of the free connections; see QoreDbiForkContainer
    DLLLOCAL QoreDbiForkContainer<free_list_t>& dbgFreeList() {
        return free_list;
    }
#endif

    using AbstractPrivateData::deref;
    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        // a method that still ran in another thread when the object was deleted can have opened a connection or set a
        // value since
        if (ROdereference()) {
            if (idle_timeout_ms) {
                stopIdleReaper();
            }
            // the connections are closed here, where an error closing one can be raised
            closeConnections(xsink);
            releaseValues(xsink);
            delete this;
        }
    }

    DLLLOCAL void destructor(ExceptionSink* xsink);
    //! Does the same as the destructor for an object that is deleted without it (its constructor or its copy()
    //! failed, for example)
    /** The connections are closed with the last reference (see deref()): another thread can be using one
    */
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        destructor(xsink);
    }
    //! releases the warning callback with its argument and the values of the configuration
    /** Called when the object is deleted, with or without its destructor, and with the last reference, as a method that
        still runs in another thread can set them
    */
    DLLLOCAL void releaseValues(ExceptionSink* xsink);
    DLLLOCAL virtual void cleanup(ExceptionSink* xsink) override;
    DLLLOCAL QoreValue select(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* selectRow(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL QoreValue selectRows(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL QoreValue selectTyped(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL QoreColumnarResult* selectColumnar(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL QoreValue selectRowsTyped(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink);
    //! refuses a call by a mutation observer that the call that it observes cannot go on after
    /** @return 0 if the call can be made, -1 if an exception was raised; see qore_ds_private::checkNotInObserver()
    */
    DLLLOCAL int checkNotInObserver(const char* call, ExceptionSink* xsink);

    DLLLOCAL int beginTransaction(ExceptionSink* xsink);
    DLLLOCAL QoreValue exec(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL QoreValue execRaw(const QoreString* sql, ExceptionSink* xsink);
    DLLLOCAL int bulkLoadBegin(const QoreString* table, const QoreListNode* columns, const QoreHashNode* options,
        ExceptionSink* xsink);
    DLLLOCAL int bulkLoadRows(const QoreHashNode* rows, ExceptionSink* xsink);
    DLLLOCAL int bulkLoadEnd(bool success, ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* describe(const QoreString* query_str, const QoreListNode* args, ExceptionSink* xsink);
    DLLLOCAL int commit(ExceptionSink* xsink);
    DLLLOCAL int rollback(ExceptionSink* xsink);
    DLLLOCAL QoreStringNode* toString();
    DLLLOCAL unsigned getMin() const;
    DLLLOCAL unsigned getMax() const;
    DLLLOCAL QoreStringNode* getPendingUsername() const;
    DLLLOCAL QoreStringNode* getPendingPassword() const;
    DLLLOCAL QoreStringNode* getPendingDBName() const;
    DLLLOCAL QoreStringNode* getPendingDBEncoding() const;
    DLLLOCAL QoreStringNode* getPendingHostName() const;
    DLLLOCAL int getPendingPort() const;
    //! appends the masked description of the pool with its pending host and port, read together (qore#6988)
    DLLLOCAL void appendMaskedPendingDesc(QoreString& str) const;
    DLLLOCAL const QoreEncoding* getQoreEncoding() const;
    DLLLOCAL const DBIDriver* getDriver() const {
        return first_ds->getDriver();
    }
    //! sets the name of the connection that the pool was created for, once (qore#7016)
    DLLLOCAL int setConnectionName(const QoreString& name, ExceptionSink* xsink) {
        return connection_name.set(name, xsink);
    }

    //! returns the name of the connection that the pool was created for with a reference, or nullptr
    DLLLOCAL QoreStringNode* getConnectionName() const {
        return connection_name.getReferencedName();
    }

    DLLLOCAL const char* getDriverName() const {
        return first_ds->getDriverName();
    }

    DLLLOCAL QoreListNode* getCapabilityList() const;
    DLLLOCAL int getCapabilities() const;

    DLLLOCAL QoreValue getServerVersion(ExceptionSink* xsink);
    DLLLOCAL QoreValue getClientVersion(ExceptionSink* xsink) {
        return first_ds->getClientVersion(xsink);
    }

    DLLLOCAL QoreStringNode* getDriverRealName(ExceptionSink* xsink);

    DLLLOCAL bool inTransaction();

    DLLLOCAL QoreHashNode* getOptionHash() const {
        return first_ds->getOptionHash();
    }

    DLLLOCAL QoreValue getOption(const char* opt, ExceptionSink* xsink) {
        return first_ds->getOption(opt, xsink);
    }

    // mutation observer API; the context is owned by the pool config and shared by every connection
    DLLLOCAL void setMutationObserver(ResolvedCallReferenceNode* observer, int64 event_mask, QoreValue arg,
            ExceptionSink* xsink);
    DLLLOCAL void clearMutationObserver(ExceptionSink* xsink);
    DLLLOCAL bool hasMutationObserver() const;
    DLLLOCAL int pushMutationDeclaration(const QoreHashNode* info, ExceptionSink* xsink);
    DLLLOCAL int popMutationDeclaration(ExceptionSink* xsink);

    //! returns the mutation context of the pool, or nullptr if it has none yet, for the check of a change of it
    //! (SqlMutationGuardedChange; qore#6948); valid while the pool exists
    DLLLOCAL const SqlMutationContext* getMutationContextForCheck() const {
        AutoLocker vl(values_m);
        return config.getMutationContext();
    }
    //! pushes a declaration of the calling code, which \a scope describes (qore#9040); see
    //! SqlMutationContext::pushDeclaration()
    DLLLOCAL int pushMutationDeclaration(const QoreHashNode* info, SqlMutationDeclarationScope& scope,
            SqlMutationDeclarationTicket* ticket, ExceptionSink* xsink);
    //! removes a declaration of the calling code, which \a scope describes (qore#9040); see
    //! SqlMutationContext::popDeclaration()
    DLLLOCAL int popMutationDeclaration(const SqlMutationDeclarationScope& scope, SqlMutationDeclarationTicket* ticket,
            ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getMutationDeclaration() const;
    DLLLOCAL int reportMutationStreamBegin(int64 declared_bytes, ExceptionSink* xsink);
    DLLLOCAL int reportMutationStreamProgress(int64 consumed_bytes, ExceptionSink* xsink);
    DLLLOCAL int reportMutationStreamEnd(int64 consumed_bytes, bool ok, ExceptionSink* xsink);

#ifdef DEBUG
    //! arms a one-shot debug connection abort on the pool-wide context; see lib/ql_debug.cpp
    DLLLOCAL void dbgArmConnectionAbort(const char* op_id, int when, bool observer_statement);

    //! waits until at least \a count threads wait for a free connection; see lib/ql_debug.cpp
    /** @return true if that many threads are waiting, false if the timeout expired first
    */
    DLLLOCAL bool dbgWaitForWaiters(unsigned count, int timeout_ms);

    //! adds the given microseconds to the measured time of the next wait for a free connection; see lib/ql_debug.cpp
    /** The time is added once, by the next thread that ends a wait, and then reset
    */
    DLLLOCAL void dbgAddNextWait(int64 us);

    //! returns the number of connections that the storage of the pool has room for and the number it created; see
    //! lib/ql_debug.cpp
    DLLLOCAL void dbgGetStorage(unsigned& cap, unsigned& connections) const;

    //! makes the next growth of the storage of the connections fail with std::bad_alloc; see lib/ql_debug.cpp
    DLLLOCAL void dbgFailNextStorageGrowth();

    //! debug helpers for idle connection timeout tests (qore#9913); see lib/ql_debug.cpp
    DLLLOCAL QoreHashNode* dbgIdleInfo() const;
    DLLLOCAL bool dbgIdleWait(int what, int64 arg, int timeout_ms);
    DLLLOCAL void dbgIdleCtrl(int op, int64 arg);
#endif

    // functions supporting DatasourceStatementHelper
    DLLLOCAL DatasourceStatementHelper* helperRefSelfImpl() override {
        ref();
        return this;
    }

    // implementing DatasourceStatementHelper virtual functions
    DLLLOCAL virtual void helperDestructorImpl(QoreSQLStatement* s, ExceptionSink* xsink) override {
        deref(xsink);
    }

    DLLLOCAL virtual Datasource* helperStartActionImpl(ExceptionSink* xsink, bool& new_transaction) override {
        return getDS(new_transaction, xsink);
    }

    DLLLOCAL virtual Datasource* helperStartActionNoConnectImpl(ExceptionSink* xsink, bool& new_transaction,
            bool& connected) override {
        // only a connection that the thread already holds is used
        new_transaction = false;
        Datasource* ds = findAllocatedDS();
        if (!ds) {
            connected = false;
        }
        return ds;
    }

    //! returns true if the calls of the current thread are refused because its transaction was lost
    DLLLOCAL bool hasLostTransaction();

    //! returns true if a commit or rollback ends a lost transaction of this thread without using a connection
    DLLLOCAL bool endsLostTransaction();

    //! refuses a call of a thread whose transaction was lost, before a connection is allocated for it
    /** @return 0 if the call can go on, -1 if an exception was raised
    */
    DLLLOCAL int checkLostTransaction(const char* what, ExceptionSink* xsink) {
        return hasLostTransaction() ? qore_ds_private::raiseLostTransaction(what, xsink) : 0;
    }

    DLLLOCAL virtual bool helperHasLostTransactionImpl() override {
        return hasLostTransaction();
    }

    DLLLOCAL virtual bool helperEndsLostTransactionImpl() override {
        return endsLostTransaction();
    }

    DLLLOCAL virtual const qore_ds_identity_t& helperGetIdentityImpl() const override {
        return identity;
    }

    DLLLOCAL virtual bool helperHeldByCurrentThreadImpl(Datasource* ds) override {
        return findAllocatedDS() == ds;
    }

    DLLLOCAL virtual void helperEndActionNoConnectImpl(bool new_transaction) override {
        // no connection was allocated for the action
        assert(!new_transaction);
    }

    DLLLOCAL virtual Datasource* helperEndActionImpl(char cmd, bool new_transaction, ExceptionSink* xsink,
            bool) override {
        //printd(5, "DatasourcePool::helperEndAction() cmd: %d '%s', nt: %d\n", cmd, DAH_TEXT(cmd), new_transaction);
        if (cmd == DAH_RELEASE) {
            // the connection of a call that a mutation observer makes is released by the call that it observes
            freeDSIfHeld(nullptr, xsink);
            return 0;
        }

        return getAllocatedDS();
    }

    DLLLOCAL bool currentThreadInTransaction() const {
        SafeLocker sl((QoreThreadLock*)this);
        // in a child process created with fork(), a connection that the thread held in the parent is not held here
        if (fork_generation != qore_fork_get_generation()) {
            return false;
        }
        const thread_use_t* tm = tmap.peek();
        // a transaction that was lost with its connection must still be ended
        return (tm && tm->find(q_gettid()) != tm->end()) || qore_thread_has_lost_transaction(identity);
    }

    DLLLOCAL int64 currentThreadTransactionId() const {
        SafeLocker sl((QoreThreadLock*)this);
        // in a child process created with fork(), a connection that the thread held in the parent is not held here
        if (fork_generation != qore_fork_get_generation()) {
            return 0;
        }
        const thread_use_t* tm = tmap.peek();
        if (!tm) {
            return 0;
        }
        thread_use_t::const_iterator i = tm->find(q_gettid());
        return i == tm->end() ? 0 : tx_id_list[i->second];
    }

    DLLLOCAL QoreHashNode* getConfigHash(ExceptionSink* xsink);
    DLLLOCAL QoreStringNode* getConfigString(ExceptionSink* xsink);

    DLLLOCAL void clearWarningCallback(ExceptionSink* xsink);
    DLLLOCAL void setWarningCallback(int64 warning_ms, ResolvedCallReferenceNode* cb, QoreValue arg, ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getUsageInfo() const;

    DLLLOCAL void setErrorTimeout(unsigned t_ms) {
        // a thread waiting for a connection reads the timeout with the pool lock held
        AutoLocker al(static_cast<QoreThreadLock*>(this));
        tl_timeout_ms = t_ms;
    }

    DLLLOCAL unsigned getErrorTimeout() const {
        AutoLocker al(static_cast<QoreThreadLock*>(const_cast<DatasourcePool*>(this)));
        return tl_timeout_ms;
    }

    DLLLOCAL int64 getIdleTimeout() const {
        return idle_timeout_ms;
    }

    DLLLOCAL void setEventQueue(Queue* q, QoreValue arg, ExceptionSink* xsink);

    //! returns the Qore values held by the pool (warning callback/arg, options, event queue/arg, mutation observer/arg)
    //! for the sandbox trusted-value check, or nullptr if the lock is contended or allocation fails
    DLLLOCAL QoreListNode* getValuesForCheck() const;
};

DLLLOCAL QoreListNode* qore_datasource_pool_check_values(AbstractPrivateData* pd);

class DatasourcePoolActionHelper {
protected:
    DatasourcePool& dsp;
    ExceptionSink* xsink;
    Datasource* ds;
    bool new_ds;
    // true if the call keeps a connection that was allocated for it although it started no transaction
    bool hold = false;
    char cmd;

public:
    DLLLOCAL DatasourcePoolActionHelper(DatasourcePool& n_dsp, ExceptionSink* n_xsink, char n_cmd = DAH_NOCHANGE) : dsp(n_dsp), xsink(n_xsink), new_ds(false), cmd(n_cmd) {
        ds = dsp.getDS(new_ds, xsink);
    }

    /* release the connection if:
            1) the connection was aborted (exception already raised)
            2) the connection was acquired for this call, and
                the command was NOCHANGE, meaning, leave the connection in the same state it was before the call
            3) the connection was acquired for this call, and the call started no transaction, unless the call holds
                it (see holdConnection())
    */
    DLLLOCAL ~DatasourcePoolActionHelper();

    //! keeps the connection with the thread until commit() or rollback() although no transaction was started
    /** For a call that leaves state in the connection that later calls of the thread need, such as the declared size
        of a stream (qore#10069)
    */
    DLLLOCAL void holdConnection() {
        assert(cmd == DAH_ACQUIRE);
        hold = true;
    }

    // issue #3509: allow connections to be released if a beginTransaction() cmd fails on a new datasource
    DLLLOCAL void releaseNew() {
        assert(cmd == DAH_ACQUIRE);
        if (new_ds) {
            cmd = DAH_RELEASE;
        }
    }

#if 0
    DLLLOCAL void addSQL(const QoreString* sql) {
        if (ds && !((cmd == DAH_RELEASE) || (new_ds && (cmd == DAH_NOCHANGE)) || ds->wasConnectionAborted()))
            dsp.addSQL(cmd == DAH_NOCHANGE ? "select" : "exec", sql);
    }
#endif

    DLLLOCAL operator bool() const { return ds; }

    DLLLOCAL Datasource* operator*() const { return ds; }
    DLLLOCAL Datasource* operator->() const { return ds; }
};

#endif
