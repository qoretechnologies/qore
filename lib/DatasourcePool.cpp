/*
    DatasourcePool.cpp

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
#include "qore/intern/DatasourcePool.h"
#include "qore/intern/qore_ds_private.h"
#include "qore/intern/ManagedDatasource.h"
#include "qore/intern/QoreQueueIntern.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/qore_thread_intern.h"
#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

DatasourcePoolActionHelper::~DatasourcePoolActionHelper() {
    if (!ds)
        return;

    dsp.endActionIfHeld(ds, cmd, new_ds, hold, xsink);
}

DatasourceConfig::DatasourceConfig(DBIDriver* n_driver, const char* n_user, const char* n_pass, const char* n_db,
        const char* n_encoding, const char* n_host, int n_port, const QoreHashNode* n_opts, Queue* n_q,
        QoreValue n_arg, const qore_ds_option_setter* source) :
        driver(n_driver), user(n_user ? n_user : ""), pass(n_pass ? n_pass : ""), db(n_db ? n_db : ""),
        encoding(n_encoding ? n_encoding : ""), host(n_host ? n_host : ""), port(n_port),
        // the code that creates the pool configures the options of all of its connections (qore#5741); created
        // before the reference to the options is taken, as it can fail
        opt_setter(qore_ds_option_setter::getCaller(source)),
        // the code that creates the pool is its creator, and the creator of each of its connections (qore#6142)
        creators(qore_ds_make_creators(opt_setter)),
        opts(n_opts ? n_opts->hashRefSelf() : nullptr), q(n_q), arg(n_arg) {
}

// returns the first creator that is not a copier, or the first creator if all of them are copiers (qore#8320)
static qore_ds_setter_t qore_ds_first_chooser(const std::vector<qore_ds_setter_t>& creators) {
    assert(!creators.empty());
    for (const qore_ds_setter_t& c : creators) {
        if (!c->isCopier()) {
            return c;
        }
    }
    return creators.front();
}

DatasourceConfig::DatasourceConfig(DBIDriver* n_driver, qore_ds_copy_snapshot&& snap) :
        driver(n_driver), user(snap.pending.username), pass(snap.pending.password), db(snap.pending.dbname),
        encoding(snap.pending.db_encoding), host(snap.pending.hostname), port(snap.pending.port),
        // a value or option without a setter of its own was chosen by the creators of the original, not by the
        // copier, which the raw datasource check skips (qore#8320)
        opt_setter(qore_ds_first_chooser(*snap.creators)),
        creators(std::move(snap.creators)),
        opt_setters(std::move(snap.opts.getSetters())),
        opts(snap.opts.releaseOptions()), q(nullptr) {
    assert(opt_setter);
    for (unsigned i = 0; i < QDCP_COUNT; ++i) {
        param_setters[i] = std::move(snap.pending.setter[i]);
    }
}

ManagedDatasource* DatasourceConfig::newDatasource(const qore_ds_setter_t& copier, ExceptionSink* xsink) const {
    qore_ds_creators_t cr = qore_ds_merge_creators(copier, creators);
    ReferenceHolder<ManagedDatasource> ds(new ManagedDatasource(driver), xsink);
    qore_ds_private* dspriv = qore_ds_private::get(**ds);
    {
        // the object is not shared yet; the creator that the constructor recorded for the calling code is replaced,
        // and released with cr after the lock
        QoreDsLock al(dspriv->m);
        qore_ds_pending_params::View v(dspriv->pending, al);
        v.creators().swap(cr);
    }
    // the values and options keep their setters, as for a connection of the pool (get())
    qore_ds_setter_t setter;
    if (!user.empty()) {
        setter = getValueSetter(QDCP_USER);
        dspriv->setPendingParam(QDCP_USER, user.c_str(), setter);
    }
    if (!pass.empty()) {
        setter = getValueSetter(QDCP_PASS);
        dspriv->setPendingParam(QDCP_PASS, pass.c_str(), setter);
    }
    if (!db.empty()) {
        setter = getValueSetter(QDCP_DB);
        dspriv->setPendingParam(QDCP_DB, db.c_str(), setter);
    }
    if (!encoding.empty()) {
        dspriv->setPendingString(&qore_ds_pending_params::Values::db_encoding, encoding.c_str());
    }
    if (!host.empty()) {
        setter = getValueSetter(QDCP_HOST);
        dspriv->setPendingParam(QDCP_HOST, host.c_str(), setter);
    }
    if (port) {
        setter = getValueSetter(QDCP_PORT);
        dspriv->setPendingPort(port, setter);
    }
    // the code that removed or disabled an option that is not in opts chose the connections as well
    dspriv->addOptionSetters(opt_setters);
    ConstHashIterator hi(opts);
    while (hi.next()) {
        if (!strcmp(hi.getKey(), "min") || !strcmp(hi.getKey(), "max")
                || !strcmp(hi.getKey(), "idle_timeout_ms")) {
            continue;
        }
        if (dspriv->setOption(hi.getKey(), hi.get(), getOptionSetter(hi.getKey()), xsink)) {
            return nullptr;
        }
    }
    return ds.release();
}

QoreString DatasourceConfig::getMaskedDesc() const {
    QoreString str;
    q_ds_append_masked(str, driver->getName(), host.c_str(), port);
    return str;
}

DatasourceConfig::DatasourceConfig(const DatasourceConfig& old,
        const std::shared_ptr<const qore_ds_option_setter>& copier) :
        driver(old.driver), user(old.user), pass(old.pass), db(old.db), encoding(old.encoding), host(old.host),
        port(old.port), opt_setter(old.opt_setter),
        // the code that copies the pool and the creators of the original (qore#6142); created before the references
        // are taken, as it can fail
        creators(qore_ds_merge_creators(copier, old.creators)),
        opt_setters(old.opt_setters),
        opts(old.opts ? old.opts->hashRefSelf() : nullptr),
        // a copy keeps no event queue (qore#8320, qore#9059); the pool that copies the configuration sets its
        // mutation context (qore#9040)
        q(nullptr) {
    for (unsigned i = 0; i < QDCP_COUNT; ++i) {
        param_setters[i] = old.param_setters[i];
    }
}

// the first connection (opened in the DatasourcePool constructor) is passed with an xsink obj
// because invalid options can cause an exception to be thrown
Datasource* DatasourceConfig::get(DatasourceStatementHelper* dsh, ExceptionSink* xsink) const {
    assert(opt_setter);
    assert(creators);
    // owned here until it is returned, so that it is freed if its configuration cannot be stored; created with the
    // record of the pool, so that the connection never records the code that grows the pool, which can be any code
    // that uses it (qore#6142)
    std::unique_ptr<Datasource> ds(qore_ds_private::createPoolConnection(driver, dsh, qore_ds_pool_record{creators, opt_setter}));
    qore_ds_private* dspriv = qore_ds_private::get(*ds.get());

    // the values are set by the code that created the pool, not by the code running on this thread (qore#6142)
    {
        std::shared_ptr<const qore_ds_option_setter> setter;
        if (!user.empty()) {
            setter = getValueSetter(QDCP_USER);
            dspriv->setPendingParam(QDCP_USER, user.c_str(), setter);
        }
        if (!pass.empty()) {
            setter = getValueSetter(QDCP_PASS);
            dspriv->setPendingParam(QDCP_PASS, pass.c_str(), setter);
        }
        if (!db.empty()) {
            setter = getValueSetter(QDCP_DB);
            dspriv->setPendingParam(QDCP_DB, db.c_str(), setter);
        }
        if (!encoding.empty()) {
            dspriv->setPendingString(&qore_ds_pending_params::Values::db_encoding, encoding.c_str());
        }
        if (!host.empty()) {
            setter = getValueSetter(QDCP_HOST);
            dspriv->setPendingParam(QDCP_HOST, host.c_str(), setter);
        }
        if (port) {
            setter = getValueSetter(QDCP_PORT);
            dspriv->setPendingPort(port, setter);
        }
    }

    if (q) {
        q->ref();
        ds->setEventQueue(q, arg.refSelf(), nullptr);
    }

    // share the pool's mutation observer context with every connection, so that an observer
    // registered on the pool applies to connections opened later and a per-thread declaration
    // survives connection allocation and release within a transaction
    if (SqlMutationContext* mctx = getMutationContext()) {
        qore_datasource_ops(ds).setMutationContext(mctx->refSelf(), xsink);
    }

    // set options; they are recorded as set by the code that created the pool, not by the code running on this
    // thread, which can be any code that uses the pool (qore#5741)
    // the code that removed or disabled an option that is not in opts chose the connections as well
    dspriv->addOptionSetters(opt_setters);
    ConstHashIterator hi(opts);
    while (hi.next()) {
        // skip "min", "max", and "idle_timeout_ms" options
        if (!strcmp(hi.getKey(), "min") || !strcmp(hi.getKey(), "max")
                || !strcmp(hi.getKey(), "idle_timeout_ms")) {
            continue;
        }

        if (dspriv->setOption(hi.getKey(), hi.get(), getOptionSetter(hi.getKey()), xsink)) {
            break;
        }
    }

    // turn off autocommit
    ds->setAutoCommit(false);

    return ds.release();
}

DatasourcePool::DatasourcePool(ExceptionSink* xsink, DBIDriver* ndsl, const char* user, const char* pass,
                               const char* db, const char* charset, const char* hostname, unsigned mn, unsigned mx, int port, const QoreHashNode* opts,
                               Queue* q, QoreValue a, const qore_ds_option_setter* source, int64 idle_ms) :
    min(mn),
    max(mx),
    cmax(0),
    capacity(0),
    wait_count(0),
    wait_max(0),
    tl_warning_ms(0),
    idle_timeout_ms(idle_ms > 0 ? idle_ms : 0),
    tl_timeout_ms(120000),
    stats_reqs(0),
    stats_hits(0),
    warning_callback(nullptr),
    config(ndsl, user, pass, db, charset, hostname, port, opts, q, a, source),
    valid(false) {
    //assert(db != 0 && db[0]);

    assert(!(a && !q));

    // create minimum datasources if possible
    // the user name, the password and the database name are not shown (qore#6961)
    printd(5, "DatasourcePool::DatasourcePool(driver: %p charset: %s host: %s min: %d max: %d port: %d) this: %p\n",
            ndsl, charset ? charset : "(null)", hostname ? hostname : "(null)", min, max, port, this);

    init(xsink);
    forkRegister();
}

// the code that copies the pool is recorded in a step of its own, before the lock of the original is taken (qore#6142)
DatasourcePool::DatasourcePool(const DatasourcePool& old, ExceptionSink* xsink) :
    DatasourcePool(old, qore_ds_option_setter::getCopier(), xsink) {
}

DatasourcePool::DatasourcePool(const DatasourcePool& old, const std::shared_ptr<const qore_ds_option_setter>& copier,
        ExceptionSink* xsink) :
    DatasourcePool(old, copier, CopyLock(old), xsink) {
}

// the configuration and the timeouts of the pool that is copied are changed with its lock held, so they are copied
// with it held as well
DatasourcePool::DatasourcePool(const DatasourcePool& old, const std::shared_ptr<const qore_ds_option_setter>& copier,
        CopyLock&& lock, ExceptionSink* xsink, unsigned mn, unsigned mx) :
    min(mx ? mn : old.min),
    max(mx ? mx : old.max),
    cmax(0),
    capacity(0),
    wait_count(0),
    wait_max(0),
    // a copy (DatasourcePool::copy(), \a mx 0) keeps the warning callback and the mutation observer of the original,
    // as it keeps the original's owner; a new pool that the caller owns (newPool()) keeps no warning callback, and
    // the mutation observer of the original observes it, which it cannot change; no copy keeps the event queue
    // (qore#8320, qore#9059, qore#9040)
    tl_warning_ms(mx ? 0 : old.tl_warning_ms),
    idle_timeout_ms(old.idle_timeout_ms),
    tl_timeout_ms(old.tl_timeout_ms),
    stats_reqs(0),
    stats_hits(0),
    warning_callback(nullptr),
    config(old.config, copier),
    connection_name(old.connection_name),
    valid(false) {
    // the mutation context of the copy, before its connections are created: shared with the original for a copy,
    // inherited from it for a new pool; the original's is created first, with its lock held, so that an observer
    // that is registered on it later applies to the copy as well (qore#9040)
    try {
        // the context of the pool that is copied is changed, as by its setMutationObserver(), with its lock held
        SqlMutationContext* octx = const_cast<DatasourcePool&>(old).getOrCreateMutationContext();
        config.setMutationContext(mx ? new SqlMutationContext(octx) : octx->refSelf());
    } catch (const std::bad_alloc&) {
        lock.unlock();
        qore_raise_allocation_failure(xsink, "the mutation context of a DatasourcePool");
        forkRegister();
        return;
    }
    // the references are taken once the members that can fail are created, so that they cannot leak
    if (!mx) {
        warning_callback = old.warning_callback ? old.warning_callback->refRefSelf() : nullptr;
        callback_arg = old.callback_arg.refSelf();
    }
    // the connections of the copy are opened without the lock of the pool that was copied
    lock.unlock();
    init(xsink);
    forkRegister();
}

DatasourcePool::DatasourcePool(ExceptionSink* xsink, DBIDriver* ndsl, qore_ds_copy_snapshot&& snap, unsigned mn,
        unsigned mx, SqlMutationContext* mctx) :
    min(mn),
    max(mx),
    cmax(0),
    capacity(0),
    wait_count(0),
    wait_max(0),
    tl_warning_ms(0),
    idle_timeout_ms(0),
    tl_timeout_ms(120000),
    stats_reqs(0),
    stats_hits(0),
    warning_callback(nullptr),
    config(ndsl, std::move(snap)),
    valid(false) {
    assert(mn > 0 && mx >= mn);
    assert(mctx);
    // the mutation observer of the datasource observes the new pool as well, which does not change it (qore#9040);
    // set before the connections are created
    try {
        config.setMutationContext(new SqlMutationContext(mctx));
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the mutation context of a DatasourcePool");
        forkRegister();
        return;
    }
    init(xsink);
    forkRegister();
}

DatasourcePool* DatasourcePool::newPool(unsigned mn, unsigned mx, ExceptionSink* xsink) const {
    // the copier is recorded before the lock of this pool is taken (qore#6142)
    qore_ds_setter_t copier = qore_ds_option_setter::getCopier();
    return new DatasourcePool(*this, copier, CopyLock(*this), xsink, mn, mx);
}

ManagedDatasource* DatasourcePool::newDatasource(ExceptionSink* xsink) const {
    qore_ds_setter_t copier = qore_ds_option_setter::getCopier();
    // the new datasource inherits the mutation context of the pool, which is created first, so that an observer that
    // is registered on the pool later observes it as well (qore#9040); the context is changed with the pool lock held
    SqlMutationContext* mctx;
    {
        AutoLocker al((QoreThreadLock*)this);
        mctx = const_cast<DatasourcePool*>(this)->getOrCreateMutationContext();
    }
    // the configuration is immutable apart from the queue, which is not read
    ReferenceHolder<ManagedDatasource> nds(config.newDatasource(copier, xsink), xsink);
    if (!nds) {
        return nullptr;
    }
    SqlMutationContext* nctx;
    try {
        nctx = new SqlMutationContext(mctx);
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the mutation context of a Datasource");
        return nullptr;
    }
    qore_ds_private::get(**nds)->setMutationContext(nctx, xsink);
    return nds.release();
}

DatasourcePool::~DatasourcePool() {
    forkUnregister();
    //printd(5, "DatasourcePool::~DatasourcePool() this: %p\n", this);
    for (unsigned i = 0; i < cmax; ++i)
        delete pool[i];
    assert(!warning_callback);
    assert(!callback_arg);
}

// common constructor code
void DatasourcePool::init(ExceptionSink* xsink) {
    assert(xsink);
    assert(!cmax);
    // the connections opened here are stored in pool[] and tid_list[], which get room for min connections here and
    // grow up to max; a pool with no minimum or with a minimum above its maximum would grow past it (qore#8316)
    if (!min || min > max) {
        xsink->raiseException("DATASOURCEPOOL-CONSTRUCTOR-ERROR", "the minimum number of connections (%u) must be > 0 "
            "and <= the maximum number of connections (%u)", min, max);
        return;
    }
    try {
        // room for the connections opened here; more is allocated as the pool opens more (qore#8328)
        reserveStorage(min);
        while (cmax < min) {
            // the creation of a connection can raise an exception if there is an error in a driver option, for example
            std::unique_ptr<Datasource> ds(config.get(this, xsink));
            if (*xsink) {
                return;
            }
            qore_ds_private::get(*ds)->identity = identity;
            ds->open(xsink);
            if (*xsink) {
                return;
            }
            // the storage has room for it, so nothing fails until the connection is in the pool, which closes it
            pool[cmax] = ds.release();
            tid_list[cmax] = 0;
            tx_id_list[cmax] = 0;
            if (last_released_us) {
                last_released_us[cmax] = q_get_monotonic_us();
            }
            if (!cmax) {
                first_ds = pool[0];
            }
            //printd(5, "DP::init() open %s: %p (%d)\n", ndsl->getName(), pool[cmax], xsink->isEvent());
            ++cmax;
            // add to free list; if it fails, the connection is closed with the pool, which is not created
            free_list.get().push_back(cmax - 1);
        }
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the connections of a DatasourcePool");
        return;
    }
    valid = true;
}

void DatasourcePool::reserveStorage(unsigned n) {
    assert(n > cmax);
    assert(n > capacity);
    assert(n <= max);
#ifdef DEBUG
    if (dbg_fail_storage_growth) {
        dbg_fail_storage_growth = false;
        throw std::bad_alloc();
    }
#endif
    // zero-filled, as the arrays allocated for the maximum were, so that an entry is never read uninitialized
    std::unique_ptr<Datasource*[]> new_pool(new Datasource*[n]());
    std::unique_ptr<int[]> new_tid_list(new int[n]());
    std::unique_ptr<int64[]> new_tx_id_list(new int64[n]());
    std::unique_ptr<int64[]> new_last_released_us;
    if (idle_timeout_ms) {
        new_last_released_us.reset(new int64[n]());
    }
    std::copy(pool.get(), pool.get() + cmax, new_pool.get());
    std::copy(tid_list.get(), tid_list.get() + cmax, new_tid_list.get());
    std::copy(tx_id_list.get(), tx_id_list.get() + cmax, new_tx_id_list.get());
    if (new_last_released_us && last_released_us) {
        std::copy(last_released_us.get(), last_released_us.get() + cmax, new_last_released_us.get());
    }
    // a child process created with fork() while this thread replaces the arrays reads them in forkCheckUnlocked()
    // with the pool lock that it held: each array is filled before it replaces the old one with a single store, and
    // the old ones are freed after all are replaced, so the child reads the first cmax entries of either.  Compiler
    // fences are enough: fork() copies the address space at a point in each thread's program order (the kernel
    // write-protects the parent's pages and flushes the TLB, which completes every store made before it, and a
    // later store faults until the copy is done), so only the order in which the compiler emits the stores matters
    std::atomic_signal_fence(std::memory_order_seq_cst);
    pool.swap(new_pool);
    tid_list.swap(new_tid_list);
    tx_id_list.swap(new_tx_id_list);
    if (new_last_released_us) {
        last_released_us.swap(new_last_released_us);
    }
    // the capacity is stored after all arrays, so that a child never grows past the end of an old array
    std::atomic_signal_fence(std::memory_order_seq_cst);
    capacity = n;
}

int DatasourcePool::forkCheckUnlocked(ExceptionSink* xsink, QoreDbiForkCheck mode, bool remove_resource) {
    const unsigned gen = qore_fork_get_generation();
    const int tid = q_gettid();
    if (fork_generation == gen) {
        // a transaction of the parent that an action without a connection gave up
        if (fork_lost_tx_tid && mode != QoreDbiForkCheck::Defer) {
            const bool raise = mode == QoreDbiForkCheck::Raise && fork_lost_tx_tid == tid;
            if (raise || mode == QoreDbiForkCheck::Discard) {
                fork_lost_tx_tid = 0;
            }
            if (raise) {
                qore_dbi_raise_fork_error(xsink, *first_ds, QoreDbiForkReasonPoolTransaction);
                return -1;
            }
        }
        return 0;
    }
    // the free list of the child is made before anything is changed, so that the check is made again if it cannot be
    // (no memory)
    std::unique_ptr<free_list_t> fl(new free_list_t);
    for (unsigned i = 0; i < cmax; ++i) {
        fl->push_back(i);
    }
    fork_generation = gen;
    bool held = false;
    bool in_transaction = false;
    for (unsigned i = 0; i < cmax; ++i) {
        if (tid_list[i] == tid) {
            held = true;
            in_transaction = pool[i]->isInTransaction();
        }
        tid_list[i] = 0;
        tx_id_list[i] = 0;
        if (last_released_us) {
            last_released_us[i] = 0;
        }
        qore_ds_private* priv = qore_ds_private::get(*pool[i]);
        if (priv->isInherited()) {
            // the transaction state of a connection is the pool's: it is the state of the thread that held it
            priv->abandon();
        }
    }
    // the allocations of the parent's threads are forgotten; the containers are given up without any operation on
    // them, as a thread of the parent can have been changing them when the process was copied (qore#8331)
    tmap.giveUp();
    free_list.replace(std::move(fl));
    if (held && remove_resource) {
        // the resource that the forking thread registered in the parent would end the parent's transaction
        remove_thread_resource(this);
    }
    if (in_transaction) {
        if (mode == QoreDbiForkCheck::Raise) {
            qore_dbi_raise_fork_error(xsink, *first_ds, QoreDbiForkReasonPoolTransaction);
            return -1;
        }
        if (mode == QoreDbiForkCheck::Defer) {
            fork_lost_tx_tid = tid;
        }
    }
    return 1;
}

void DatasourcePool::cleanup(ExceptionSink* xsink) {
   int tid = q_gettid();

   // thread must have a Datasource allocated
   SafeLocker sl((QoreThreadLock *)this);
   // in a child process created with fork(), the connection that the thread held in the parent is given up: its
   // transaction belongs to the parent, so nothing is rolled back (the thread resource is being run, so it is not
   // removed)
   if (forkCheckUnlocked(xsink, QoreDbiForkCheck::Discard, false)) {
       return;
   }
   thread_use_t::iterator i = tmap.get().find(tid);
   assert(i != tmap.get().end());
   // defensive guard for release builds where assert() is compiled out
   if (i == tmap.get().end()) {
       return;
   }
   int idx = i->second;
   // the storage is replaced when the pool grows, so the connection is read with the lock held
   Datasource* ds = pool[idx];
   sl.unlock();

   qore_ds_private* priv = qore_ds_private::get(*ds);
   if (QoreDsObserverCall::isNested(priv)) {
       // a mutation observer cleans up the resources of its thread: the call that it observes rolls the transaction
       // back and releases the connection when it ends
       priv->observer_end = true;
       priv->checkNotInObserver("throw_thread_resource_exceptions", xsink, true);
       return;
   }

#ifndef DEBUG_1
   xsink->raiseException("DATASOURCEPOOL-LOCK-EXCEPTION", "%s: TID %d terminated while in a transaction with connection %d; transaction will be automatically rolled back and the datasource returned to the pool", config.getMaskedDesc().c_str(), tid, idx);
#else
   QoreString* sql = getAndResetSQL();
   xsink->raiseException("DATASOURCEPOOL-LOCK-EXCEPTION", "%s: TID %d terminated while in a transaction; transaction will be automatically rolled back and the datasource returned to the pool\n%s", config.getMaskedDesc().c_str(), tid, sql ? sql->getBuffer() : "<no data>");
   if (sql)
      delete sql;
#endif

   // execute rollback on Datasource before releasing to pool
   ds->rollback(xsink);
   priv->endObservedAction(false, xsink);

   // grab lock to add to free list and erase thread map entry; re-find tid so a callback during rollback() that
   // already released this thread's connection cannot cause a double push onto free_list or erase of an invalid iterator
   sl.lock();
   i = tmap.get().find(tid);
   if (i == tmap.get().end() || i->second != idx) {
       return;
   }
   tid_list[idx] = 0;
   tx_id_list[idx] = 0;
   // erase thread map entry
   tmap.get().erase(i);
   if (idle_timeout_ms) {
       freeDSIdleLocked(idx, sl);
       return;
   }
   free_list.get().push_back(idx);
   // signal any waiting threads
   if (wait_count)
      signal();
}

void DatasourcePool::destructor(ExceptionSink* xsink) {
    //printd(5, "DatasourcePool::destructor() this: %p\n", this);
    SafeLocker sl((QoreThreadLock*)this);

    // in a child process created with fork(), the connections of the parent are given up first: nothing is rolled
    // back or sent on them
    forkCheckUnlocked(xsink, QoreDbiForkCheck::Discard);

    // mark object as invalid in case any threads are waiting on a free Datasource
    valid = false;
    if (idle_timeout_ms) {
        stopIdleReaperLocked(sl);
    }

    int tid = q_gettid();
    thread_use_t* tm = tmap.peek();
    thread_use_t::iterator i{};
    bool found = tm && (i = tm->find(tid)) != tm->end();
    unsigned curr = found ? i->second : (unsigned)-1;

    for (unsigned j = 0; j < cmax; ++j) {
        if (j != curr && pool[j]->isInTransaction())
            xsink->raiseException("DATASOURCEPOOL-ERROR", "%s: TID %d deleted DatasourcePool while TID %d using connection %d/%d was in a transaction", config.getMaskedDesc().c_str(), q_gettid(), tid_list[j], j + 1, cmax);
    }

    qore_ds_private* curr_priv = found ? qore_ds_private::get(*pool[curr]) : nullptr;
    if (found && QoreDsObserverCall::isNested(curr_priv)) {
        // the object is deleted in a mutation observer: the call that it observes holds a reference of the pool, rolls
        // the transaction back and releases the connection when it ends
        curr_priv->observer_end = true;
        sl.unlock();
        curr_priv->checkNotInObserver("destructor", xsink, true);
    } else if (found && pool[curr]->isInTransaction()) {
        xsink->raiseException("DATASOURCEPOOL-LOCK-EXCEPTION", "%s: TID %d deleted DatasourcePool while in a transaction; transaction will be automatically rolled back", config.getMaskedDesc().c_str(), tid);
        // the storage is replaced when the pool grows, so the connection is read with the lock held
        Datasource* ds = pool[curr];
        sl.unlock();

        // execute rollback on Datasource before releasing to pool
        ds->rollback(xsink);
        curr_priv->endObservedAction(false, xsink);

        freeDSIfHeld(ds, xsink);
    }

    releaseValues(xsink);
}

void DatasourcePool::releaseValues(ExceptionSink* xsink) {
    ResolvedCallReferenceNode* old_wc = nullptr;
    QoreValue old_cb_arg;
    // the configuration's values, which the visitor reads under values_m only, are taken out under it and released
    // after it, like the warning callback: a thread inside a pool method can hold the private data across the
    // destructor, so the visitor can run concurrently with it (qore#6948)
    DatasourceConfig::visited_values old_config_values;
    {
        AutoLocker vl(values_m);
        if (warning_callback) {
            old_wc = warning_callback;
            old_cb_arg = callback_arg;
            warning_callback = nullptr;
            callback_arg = QoreValue();
        }
        config.takeVisitedValues(old_config_values);
    }
    if (old_wc) {
        old_wc->deref(xsink);
        old_cb_arg.discard(xsink);
    }
    old_config_values.del(xsink);
}

#if 0
void DatasourcePool::addSQL(const char* cmd, const QoreString* sql) {
   QoreString* str = thread_local_storage.get();
   if (!str)
      str = new QoreString;
   else
      str->concat('\n');
   str->sprintf("%s(): %s", cmd, sql->getBuffer());
   thread_local_storage.set(str);
}

void DatasourcePool::resetSQL() {
   QoreString* str = thread_local_storage.get();
   if (str) {
      delete str;
      thread_local_storage.set(nullptr);
   }
}

QoreString* DatasourcePool::getAndResetSQL() {
   QoreString* str = thread_local_storage.get();
   thread_local_storage.set(nullptr);
   return str;
}
#endif

void DatasourcePool::freeDS(ExceptionSink* xsink) {
   // remove from thread resource list
   //printd(5, "DatasourcePool::freeDS() remove_thread_resource(this: %p)\n", this);

   remove_thread_resource(this);

   int tid = q_gettid();

   if (idle_timeout_ms) {
      freeDSIdle(tid, xsink);
      return;
   }

   AutoLocker al((QoreThreadLock*)this);

   thread_use_t::iterator i = tmap.get().find(tid);
   // the thread must hold a connection: see freeDSIfHeld()
   assert(i != tmap.get().end());
   if (i == tmap.get().end()) {
      return;
   }
   assert(!pool[i->second]->isInTransaction());
   free_list.get().push_back(i->second);
   tid_list[i->second] = 0;
   tx_id_list[i->second] = 0;

   // issue 1250: close any other statements created on this datasource
   qore_ds_private::get(*pool[i->second])->transactionDone(true, true, xsink);

   tmap.get().erase(i);

   if (wait_count)
      signal();
}

void DatasourcePool::freeDSIdle(int tid, ExceptionSink* xsink) {
    SafeLocker sl((QoreThreadLock*)this);
    thread_use_t::iterator i = tmap.get().find(tid);
    assert(i != tmap.get().end());
    if (i == tmap.get().end()) {
        return;
    }
    int idx = i->second;
    assert(!pool[idx]->isInTransaction());
    tid_list[idx] = 0;
    tx_id_list[idx] = 0;
    qore_ds_private::get(*pool[idx])->transactionDone(true, true, xsink);
    tmap.get().erase(i);
    freeDSIdleLocked(idx, sl);
}

void DatasourcePool::freeDSIdleLocked(int idx, SafeLocker& sl) {
    free_list_t& fl = free_list.get();
    if (pool[idx]->isOpen()) {
        last_released_us[idx] = q_get_monotonic_us();
        // MRU order when idle_timeout_ms is active, keeping first_ds (idx 0) at the front so light traffic
        // reuses the hot minimum connections while excess connections at the tail age out (qore#9913)
        if (idx == 0 || fl.empty() || fl.front() != 0) {
            fl.push_front(idx);
        } else {
            fl.insert(fl.begin() + 1, idx);
        }
    } else {
        last_released_us[idx] = 0;
        fl.push_back(idx);
    }

    if (wait_count) {
        signal();
    }
    bool has_closable = false;
    if (valid && !reaper_stop && !reaper_running && countOpenLocked(has_closable) > min && has_closable) {
        startOrFallbackIdleReaperLocked(sl);
    }
}

unsigned DatasourcePool::countOpenLocked(bool& has_closable) {
    has_closable = false;
    const free_list_t* fl = free_list.peek();
    const thread_use_t* tm = tmap.peek();
    unsigned open_effective = tm ? static_cast<unsigned>(tm->size()) : 0;
    if (fl) {
        for (int idx : *fl) {
            if (pool[idx]->isOpen()) {
                ++open_effective;
                if (idx != 0) {
                    has_closable = true;
                }
            }
        }
    }
    return open_effective;
}

int64 DatasourcePool::collectExpiredIdleLocked(std::vector<std::pair<int, Datasource*>>& to_close) {
    to_close.clear();
    bool has_closable = false;
    unsigned open_effective = countOpenLocked(has_closable);
    if (!has_closable || open_effective <= min) {
        return 0;
    }
    unsigned removable = open_effective - min;
    const int64 now = q_get_monotonic_us();
    const int64 timeout_us = idle_timeout_ms * 1000;
    int64 earliest_us = 0;

    // scan from the back (oldest MRU entries first); never close first_ds (idx 0) or an in-transaction connection;
    // capture pool[idx] under the pool lock because reserveStorage() replaces pool[] when the pool grows
    free_list_t& fl = free_list.get();
    for (auto it = fl.end(); it != fl.begin(); ) {
        --it;
        int idx = *it;
        Datasource* ds = pool[idx];
        if (idx == 0 || !ds->isOpen() || ds->isInTransaction()) {
            continue;
        }
        int64 rel = last_released_us[idx];
        if (removable > 0 && (now - rel) >= timeout_us) {
            to_close.emplace_back(idx, ds);
            tid_list[idx] = REAPER_TID;
            it = fl.erase(it);
            --removable;
        } else if (!earliest_us || rel < earliest_us) {
            earliest_us = rel;
        }
    }
    return removable ? earliest_us : 0;
}

void DatasourcePool::closeIdleSlotsUnlocked(const std::vector<std::pair<int, Datasource*>>& to_close, SafeLocker& sl,
        bool is_fallback) {
    if (is_fallback) {
        ++fallback_closing;
    }
    sl.unlock();

    for (const auto& item : to_close) {
        Datasource* const ds = item.second;
#ifdef DEBUG
        if (!is_fallback) {
            AutoLocker dl((QoreThreadLock*)this);
            if (dbg_pause_idle_close) {
                dbg_idle_closing = true;
                dbg_idle_cond.broadcast();
                while (dbg_pause_idle_close == 1 || (dbg_pause_idle_close == 2 && !reaper_stop)) {
                    dbg_idle_cond.wait((QoreThreadLock*)this);
                }
                dbg_idle_closing = false;
                dbg_idle_cond.broadcast();
            }
        }
#endif
        ExceptionSink close_xsink;
        ds->close(&close_xsink);
        if (close_xsink) {
            printd(1, "DatasourcePool::closeIdleSlotsUnlocked() %s: error closing idle connection %d\n",
                config.getMaskedDesc().c_str(), item.first);
            try {
                qore_dbi_private::reportCloseWarnings(ds, close_xsink);
            } catch (const std::bad_alloc&) {
                close_xsink.clear();
            }
        }
    }

    sl.lock();
    for (const auto& item : to_close) {
        const int idx = item.first;
        tid_list[idx] = 0;
        if (last_released_us) {
            last_released_us[idx] = 0;
        }
        free_list.get().push_back(idx);
#ifdef DEBUG
        ++dbg_idle_closed;
#endif
    }
    if (is_fallback) {
        --fallback_closing;
        if (reaper_stop && !fallback_closing) {
            idle_done_cond.broadcast();
        }
    }
    if (wait_count) {
        broadcast();
    }
#ifdef DEBUG
    dbg_idle_cond.broadcast();
#endif
}

void DatasourcePool::startOrFallbackIdleReaperLocked(SafeLocker& sl) {
    reaper_running = true;
#ifdef DEBUG
    bool force_fail = dbg_fail_reaper_start;
#endif
    sl.unlock();

    int rc = -1;
    ExceptionSink start_xsink;
#ifdef DEBUG
    if (!force_fail)
#endif
    {
        rc = q_start_thread(&start_xsink, idleReaperEntry, this, QTF_EXTERNAL_LIFECYCLE | QTF_NO_SANDBOX_INHERIT);
    }
    if (start_xsink) {
        start_xsink.clear();
    }
    if (rc >= 0) {
        return;
    }

    // thread start failed: release reaper_running and fall back to lazy close of already-expired excess connections
    sl.lock();
    reaper_running = false;
    idle_done_cond.broadcast();
#ifdef DEBUG
    dbg_idle_cond.broadcast();
#endif
    if (!valid || reaper_stop) {
        return;
    }
    std::vector<std::pair<int, Datasource*>> to_close;
    collectExpiredIdleLocked(to_close);
    if (!to_close.empty()) {
        closeIdleSlotsUnlocked(to_close, sl, true);
    }
}

void DatasourcePool::stopIdleReaperLocked(SafeLocker& sl) {
    reaper_stop = true;
    idle_cond.broadcast();
#ifdef DEBUG
    dbg_idle_cond.broadcast();
#endif
    while (reaper_running || fallback_closing) {
        idle_done_cond.wait((QoreThreadLock*)this);
    }
}

void DatasourcePool::stopIdleReaper() {
    SafeLocker sl((QoreThreadLock*)this);
    valid = false;
    stopIdleReaperLocked(sl);
}

void DatasourcePool::idleReaperEntry(ExceptionSink* xsink, void* arg) {
    (void)xsink;
    static_cast<DatasourcePool*>(arg)->idleReaperLoop();
}

void DatasourcePool::idleReaperLoop() {
#ifdef DEBUG
    bool no_pgm = (getProgram() == nullptr);
    QoreSandboxManager* sm = qore_find_thread_sandbox_manager_ref();
    bool no_sm = (sm == nullptr);
    if (sm) {
        sm->deref();
    }
#endif
    SafeLocker sl((QoreThreadLock*)this);
#ifdef DEBUG
    dbg_reaper_no_program = no_pgm;
    dbg_reaper_no_sandbox = no_sm;
#endif
    std::vector<std::pair<int, Datasource*>> to_close;
    while (valid && !reaper_stop && fork_generation == qore_fork_get_generation()) {
        int64 earliest_us = collectExpiredIdleLocked(to_close);
        if (!to_close.empty()) {
            closeIdleSlotsUnlocked(to_close, sl, false);
            continue;
        }
        if (!earliest_us) {
            break;
        }
        const int64 remaining_us = (earliest_us + idle_timeout_ms * 1000) - q_get_monotonic_us();
        if (remaining_us <= 0) {
            continue;
        }
        int64 wait_ms = (remaining_us + 999) / 1000;
        if (wait_ms > INT_MAX) {
            wait_ms = INT_MAX;
        }
        idle_cond.wait2((QoreThreadLock*)this, wait_ms);
    }
    reaper_running = false;
    idle_done_cond.broadcast();
#ifdef DEBUG
    dbg_idle_cond.broadcast();
#endif
}

void DatasourcePool::freeDSIfHeld(Datasource* ds, ExceptionSink* xsink) {
    {
        AutoLocker al((QoreThreadLock*)this);
        // an inherited map is given up, not read (qore#8331)
        thread_use_t* tm = tmap.peek();
        thread_use_t::iterator i{};
        if (!tm || (i = tm->find(q_gettid())) == tm->end() || (ds && pool[i->second] != ds)) {
            return;
        }
        if (QoreDsObserverCall::isNested(qore_ds_private::get(*pool[i->second]))) {
            // the call that this thread's mutation observer observes releases the connection when it ends
            return;
        }
    }
    // only this thread (or forkCheckUnlocked() after fork()) changes its own entry
    freeDS(xsink);
}

void DatasourcePool::endActionIfHeld(Datasource* ds, char cmd, bool new_ds, bool hold, ExceptionSink* xsink) {
    {
        AutoLocker al((QoreThreadLock*)this);
        // in a child process created with fork(), the connections of the parent are given up first
        forkCheckUnlocked(nullptr, QoreDbiForkCheck::Defer);
        thread_use_t* tm = tmap.peek();
        thread_use_t::iterator i{};
        if (!tm || (i = tm->find(q_gettid())) == tm->end() || pool[i->second] != ds) {
            return;
        }
    }
    qore_ds_private* priv = qore_ds_private::get(*ds);
    if (QoreDsObserverCall::isNested(priv)) {
        // the call that this thread's mutation observer observes releases the connection when it ends
        priv->keepLock();
        return;
    }
    // only this thread (or forkCheckUnlocked() after fork()) changes its own entry, and it holds the connection: the
    // pool lock is not held while a transaction is rolled back
    const bool end = priv->endObservedAction(new_ds && cmd == DAH_NOCHANGE, xsink);
    const bool keep_lock = priv->keepLock();
    // a connection that was allocated for the call is also released if the call started no transaction, as its begin
    // failed or was refused: the thread has nothing to commit or to roll back.  A call that needs the connection to stay
    // with the thread without a transaction says so (qore#10069)
    if (end || cmd == DAH_RELEASE || ds->wasConnectionAborted()
            || (new_ds && !keep_lock && (cmd == DAH_NOCHANGE || (!hold && !ds->isInTransaction())))) {
        freeDS(xsink);
    }
}

Datasource* DatasourcePool::getDS(bool &new_ds, ExceptionSink* xsink) {
   assert(xsink);
   assert(!*xsink);

   // total # of microseconds waiting for a new connection
   int64 wait_total = 0;
   Datasource* ds = getDSIntern(new_ds, wait_total, xsink);
   if (!ds) {
      assert(*xsink);
      return nullptr;
   }
   assert(ds);
   assert(!*xsink);

   assert(!(new_ds && ds->isInTransaction()));

   // only run the wait callback if we have a wait time and if no exception was raised acquiring a datasource
   if (wait_total) {
      if (checkWait(wait_total, xsink)) {
         assert(new_ds);
         // the warning callback runs outside the pool lock and may have released this thread's connection (qore#8226)
         freeDSIfHeld(ds, xsink);
         return nullptr;
      }
      if (findAllocatedDS() != ds) {
         xsink->raiseException("DATASOURCEPOOL-ERROR", "%s: TID %d warning callback released the connection "
            "before the operation started", config.getMaskedDesc().c_str(), q_gettid());
         return nullptr;
      }
   }

   // try to open Datasource if it's not open already: a connection that was allocated for this call, or the connection
   // of this thread that a lost connection closed while the call that lost it still runs (this call is made by
   // recovery code, ex: from a mutation observer; qore#8226)
   if (!ds->isOpen()) {
      if (ds->open(xsink)) {
         assert(!ds->isInTransaction());
         // the closed connection is released, whoever allocated it: the call that did (which lost the connection)
         // releases it again only if this thread still holds it (see freeDSIfHeld())
         freeDSIfHeld(ds, xsink);
         return nullptr;
      }
   }

   assert(ds->isOpen());
   assert(!*xsink);

   return ds;
}

Datasource* DatasourcePool::findAllocatedDS() {
    SafeLocker sl((QoreThreadLock*)this);
    // in a child process created with fork(), the connections of the parent are given up first
    {
        // (a transaction of the parent is raised by the next action that uses a connection)
        forkCheckUnlocked(nullptr, QoreDbiForkCheck::Defer);
    }
    thread_use_t* tm = tmap.peek();
    if (!tm) {
        return nullptr;
    }
    thread_use_t::iterator i = tm->find(q_gettid());
    return i == tm->end() ? nullptr : pool[i->second];
}

void DatasourcePool::closeConnections(ExceptionSink* xsink) {
    // in a child process created with fork(), the connections of the parent are given up: nothing is sent on them
    forkCheck(xsink, QoreDbiForkCheck::Discard);
    // no other reference to the pool exists, so no thread can hold or allocate a connection
    for (unsigned i = 0; i < cmax; ++i) {
        // an error closing a connection is raised, and the others are still closed
        pool[i]->close(xsink);
    }
}

Datasource* DatasourcePool::getAllocatedDS() {
   SafeLocker sl((QoreThreadLock*)this);
   // see if thread already has a datasource allocated
   thread_use_t::iterator i = tmap.get().find(q_gettid());
   assert(i != tmap.get().end());
   // defensive guard for release builds where assert() is compiled out
   return i == tmap.get().end() ? nullptr : pool[i->second];
}

// must be called in the lock
int DatasourcePool::checkWait(int64 wait_total, ExceptionSink* xsink) {
    assert(wait_total);

    ReferenceHolder<ResolvedCallReferenceNode> wc(xsink);

    {
        // get reference to callback and check wait threshold only while holding lock
        AutoLocker al((QoreThreadLock*)this);
        if (!warning_callback || (wait_total / 1000) < tl_warning_ms) {
            return 0;
        }

        wc = warning_callback->refRefSelf();
    }

    // build argument list
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    // the description of the pool has the user name, the password and the database name masked, as it is logged
    // (qore#6961); it is made from the immutable configuration, without a connection
    args->push(new QoreStringNode(config.getMaskedDesc()), xsink);
    args->push(wait_total, xsink);
    args->push(tl_warning_ms, xsink);
    args->push(callback_arg.refSelf(), xsink);
    wc->invoke(*args, xsink).discard(xsink);
    return *xsink ? -1 : 0;
}

Datasource* DatasourcePool::getDSIntern(bool& new_ds, int64& wait_total, ExceptionSink* xsink) {
    assert(!new_ds);

    int tid = q_gettid();

    Datasource* ds;

    SafeLocker sl((QoreThreadLock*)this);

    // in a child process created with fork(), the connections of the parent are given up first: the action uses a
    // new connection, unless it would continue a transaction of the parent
    if (forkCheckUnlocked(xsink, QoreDbiForkCheck::Raise) < 0) {
        return nullptr;
    }

    // increase request counter
    ++stats_reqs;

    // see if thread already has a datasource allocated
    thread_use_t::iterator i = tmap.get().find(tid);
    if (i != tmap.get().end()) {
        ++stats_hits;
        //printd(5, "DatasourcePool::getDSIntern() this: %p returning already allocated ds: %p\n", this, pool[i->second]);
        return pool[i->second];
    }

    // the cleanup of the pool as a thread resource rolls the transaction back, which runs the mutation observer (Qore
    // code), and that can take a connection of another pool each time when the thread ends (qore#9699)
    if (qore_check_set_thread_resource(xsink)) {
        return nullptr;
    }

    // will be a new allocation, not already in a transaction
    new_ds = true;

    // iteration flag
    bool iter = false;

    // see if there is a datasource free
    while (true) {
        if (!free_list.get().empty()) {
            free_list_t& fl = free_list.get();
            // an open connection is taken before a closed one: a connection whose open failed (a growth connection
            // the server refused, for example) is closed, and opening it again can fail again, while an open
            // connection behind it in the list serves the caller (qore#8911); the connections on the list are held by
            // no thread, so their state is read with the pool lock held
            free_list_t::iterator fli = std::find_if(fl.begin(), fl.end(),
                [this](int idx) { return pool[idx]->isOpen(); });
            if (fli == fl.end()) {
                fli = fl.begin();
            }
            int fi = *fli;
            // DEBUG
            //printf("DSP::getDS() assigning tid %d index %d from free list (%N)\n", $tid, $i, $.p[$i]);

            // the allocation is recorded before the connection leaves the free list, so that a failure to record it
            // leaves the connection free
            try {
                tmap.get().emplace(tid, fi);
            } catch (const std::bad_alloc&) {
                qore_raise_allocation_failure(xsink, "a DatasourcePool connection allocation");
                return nullptr;
            }
            if (fli == fl.begin()) {
                fl.pop_front();
            } else {
                fl.erase(fli);
            }
            ds = pool[fi];
            tid_list[fi] = tid;
            tx_id_list[fi] = ++next_tx_id;

            // increase hit counter
            if (!iter)
                ++stats_hits;
            break;
        }

        // see if we can open a new connection
        if (cmax < max) {
            // the storage, the connection and the allocation are created first; a failure leaves the pool unchanged
            try {
                if (cmax == capacity) {
                    // the storage at most doubles, up to the maximum (qore#8328)
                    reserveStorage(static_cast<unsigned>(std::min<uint64_t>(max, static_cast<uint64_t>(capacity) * 2)));
                }
                std::unique_ptr<Datasource> nds(config.get(this, xsink));
                if (*xsink) {
                    return nullptr;
                }
                qore_ds_private::get(*nds)->identity = identity;
                tmap.get().emplace(tid, cmax);
                ds = pool[cmax] = nds.release();
            } catch (const std::bad_alloc&) {
                qore_raise_allocation_failure(xsink, "a DatasourcePool connection");
                return nullptr;
            }
            tid_list[cmax] = tid;
            tx_id_list[cmax] = ++next_tx_id;
            // the new entries are stored before the count that makes them visible, so that a child created with
            // fork() never sees a count that includes an entry that is not stored yet (see reserveStorage())
            std::atomic_signal_fence(std::memory_order_seq_cst);
            ++cmax;

            // increase hit counter
            if (!iter)
                ++stats_hits;

            break;
        }

        //printd(5, "DatasourcePool::getDSIntern() this: %p tl_timeout_ms: %d max: %d\n", this, tl_timeout_ms, max);
        // otherwise we sleep until a connection becomes available
        ++wait_count;
#ifdef DEBUG
        dbg_waiter_cond.broadcast();
#endif
        // Monotonic clock for the elapsed-time measurement: a realtime clock jump
        // (NTP slewing, VM time sync) between warn_start and the post-wait read
        // would otherwise skew wait_total and cause the warning callback to mis-fire
        // (or fail to fire).  Same fix and rationale as ConnectionPool::acquire().
        int64 warn_start = q_get_monotonic_us();
        int rc = tl_timeout_ms ? wait((QoreThreadLock*)this, tl_timeout_ms) : wait((QoreThreadLock*)this);
        wait_count--;

        // add waiting time to total time
        wait_total += (q_get_monotonic_us() - warn_start);
#ifdef DEBUG
        // a time injected by a test for this wait, read and reset with the pool lock held
        if (dbg_next_wait_us) {
            wait_total += dbg_next_wait_us;
            dbg_next_wait_us = 0;
        }
#endif

        if (!valid) {
            xsink->raiseException("DATASOURCEPOOL-ERROR", "%s: DatasourcePool deleted while TID %d waiting " \
                "on a connection to become free", config.getMaskedDesc().c_str(), tid);
            return nullptr;
        }

        if (rc && tl_timeout_ms) {
            xsink->raiseException("DATASOURCEPOOL-TIMEOUT", "%s: TID %d timed out on datasource pool after " \
                "waiting " QLLD " millisecond%s for a free connection (max %d connections in use)",
                                config.getMaskedDesc().c_str(), tid,
                                tl_timeout_ms, tl_timeout_ms == 1 ? "" : "s", max);
            return nullptr;
        }

        if (!iter)
            iter = true;
        continue;
    }

    if (wait_total > wait_max)
        wait_max = wait_total;

    sl.unlock();

    // add to thread resource list
    //printd(5, "DatasourcePool::getDSIntern() set_thread_resource(this: %p) ds: %p\n", this, ds);

    qore_set_owned_thread_resource(this);

    assert(ds);
    return ds;
}

QoreValue DatasourcePool::select(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
    if (checkLostTransaction("select", xsink)) {
        return QoreValue();
    }
    DatasourcePoolActionHelper dpah(*this, xsink);
    if (!dpah)
        return QoreValue();

    return dpah->select(sql, args, xsink);
}

QoreValue DatasourcePool::selectTyped(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
    if (checkLostTransaction("selectTyped", xsink)) {
        return QoreValue();
    }
    DatasourcePoolActionHelper dpah(*this, xsink);
    if (!dpah)
        return QoreValue();

    return dpah->selectTyped(sql, args, xsink);
}

QoreColumnarResult* DatasourcePool::selectColumnar(const QoreString* sql, const QoreListNode* args,
        ExceptionSink* xsink) {
    if (checkLostTransaction("selectColumnar", xsink)) {
        return nullptr;
    }
    DatasourcePoolActionHelper dpah(*this, xsink);
    if (!dpah)
        return nullptr;

    return dpah->selectColumnar(sql, args, xsink);
}

QoreHashNode* DatasourcePool::selectRow(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
    if (checkLostTransaction("selectRow", xsink)) {
        return nullptr;
    }
   DatasourcePoolActionHelper dpah(*this, xsink);
   if (!dpah)
      return nullptr;

   return dpah->selectRow(sql, args, xsink);
}

QoreValue DatasourcePool::selectRows(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
    if (checkLostTransaction("selectRows", xsink)) {
        return QoreValue();
    }
   DatasourcePoolActionHelper dpah(*this, xsink);
   if (!dpah)
      return QoreValue();

   return dpah->selectRows(sql, args, xsink);
}

QoreValue DatasourcePool::selectRowsTyped(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
    if (checkLostTransaction("selectRowsTyped", xsink)) {
        return QoreValue();
    }
   DatasourcePoolActionHelper dpah(*this, xsink);
   if (!dpah)
      return QoreValue();

   return dpah->selectRowsTyped(sql, args, xsink);
}

QoreHashNode* DatasourcePool::describe(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
    if (checkLostTransaction("describe", xsink)) {
        return nullptr;
    }
   DatasourcePoolActionHelper dpah(*this, xsink);
   if (!dpah)
      return nullptr;

   return dpah->describe(sql, args, xsink);
}

int DatasourcePool::checkNotInObserver(const char* call, ExceptionSink* xsink) {
    Datasource* ds = findAllocatedDS();
    return ds ? qore_ds_private::get(*ds)->checkNotInObserver(call, xsink) : 0;
}

bool DatasourcePool::hasLostTransaction() {
    if (!qore_thread_has_lost_transaction(identity)) {
        return false;
    }
    // the calls of a mutation observer are not refused; a connection that was lost stays with the thread until the call
    // that the observer observes ends
    Datasource* ds = findAllocatedDS();
    return !ds || !QoreDsObserverCall::isNested(qore_ds_private::get(*ds));
}

bool DatasourcePool::endsLostTransaction() {
    if (!hasLostTransaction()) {
        return false;
    }
    Datasource* ds = findAllocatedDS();
    return !ds || !ds->isOpen();
}

int DatasourcePool::beginTransaction(ExceptionSink* xsink) {
    if (checkLostTransaction("beginTransaction", xsink)) {
        return -1;
    }
    if (checkNotInObserver("beginTransaction", xsink)) {
        return -1;
    }
    DatasourcePoolActionHelper dpah(*this, xsink, DAH_ACQUIRE);
    if (!dpah)
        return 0;

    int rc = dpah->beginTransaction(xsink);
    if (rc) {
        assert(*xsink);
        dpah.releaseNew();
    }
    // an observer of the event can have raised an exception after the transaction had started
    return rc;
}

QoreValue DatasourcePool::exec_internal(bool doBind, const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
    if (checkLostTransaction("exec", xsink)) {
        return QoreValue();
    }
   DatasourcePoolActionHelper dpah(*this, xsink, DAH_ACQUIRE);
   if (!dpah)
      return QoreValue();

   return doBind ? dpah->exec(sql, args, xsink) : dpah->execRaw(sql, args, xsink);;
}

QoreValue DatasourcePool::exec(const QoreString* sql, const QoreListNode* args, ExceptionSink* xsink) {
   return exec_internal(true, sql, args, xsink);
}

QoreValue DatasourcePool::execRaw(const QoreString* sql, ExceptionSink* xsink) {
   return exec_internal(false, sql, nullptr, xsink);
}

int DatasourcePool::bulkLoadBegin(const QoreString* table, const QoreListNode* columns,
        const QoreHashNode* options, ExceptionSink* xsink) {
    if (checkLostTransaction("bulkLoadBegin", xsink)) {
        return -1;
    }
    DatasourcePoolActionHelper dpah(*this, xsink, DAH_ACQUIRE);
    if (!dpah) {
        return -1;
    }
    return dpah->bulkLoadBegin(table, columns, options, xsink);
}

int DatasourcePool::bulkLoadRows(const QoreHashNode* rows, ExceptionSink* xsink) {
    if (checkLostTransaction("bulkLoadRows", xsink)) {
        return -1;
    }
    DatasourcePoolActionHelper dpah(*this, xsink, DAH_ACQUIRE);
    if (!dpah) {
        return -1;
    }
    return dpah->bulkLoadRows(rows, xsink);
}

int DatasourcePool::bulkLoadEnd(bool success, ExceptionSink* xsink) {
    // a load in a connection that the thread still has is ended there
    if (endsLostTransaction()) {
        return checkLostTransaction("bulkLoadEnd", xsink);
    }
    DatasourcePoolActionHelper dpah(*this, xsink, DAH_ACQUIRE);
    if (!dpah) {
        return -1;
    }
    return dpah->bulkLoadEnd(success, xsink);
}

int DatasourcePool::commit(ExceptionSink* xsink) {
    if (endsLostTransaction()) {
        qore_thread_clear_lost_transaction(identity);
        return qore_ds_private::raiseLostTransaction("commit", xsink);
    }
    if (checkNotInObserver("commit", xsink)) {
        return -1;
    }
    DatasourcePoolActionHelper dpah(*this, xsink, DAH_RELEASE);
    if (!dpah)
        return -1;

    //printd(5, "DatasourcePool::commit() this: %p ds: %p\n", this, *dpah);

    return dpah->commit(xsink);
}

int DatasourcePool::rollback(ExceptionSink* xsink) {
    if (endsLostTransaction()) {
        qore_thread_clear_lost_transaction(identity);
        return 0;
    }
    if (checkNotInObserver("rollback", xsink)) {
        return -1;
    }
    DatasourcePoolActionHelper dpah(*this, xsink, DAH_RELEASE);
    if (!dpah)
        return -1;

    //printd(5, "DatasourcePool::rollback() this: %p ds: %p\n", this, *dpah);

    return dpah->rollback(xsink);
}

QoreValue DatasourcePool::getServerVersion(ExceptionSink* xsink) {
    DatasourcePoolActionHelper dpah(*this, xsink);
    if (!dpah) {
        return QoreValue();
    }

    return dpah->getServerVersion(xsink);
}

QoreStringNode* DatasourcePool::getDriverRealName(ExceptionSink* xsink) {
    DatasourcePoolActionHelper dpah(*this, xsink);
    if (!dpah) {
        return nullptr;
    }

    return dpah->getDriverRealName(xsink);
}

QoreStringNode* DatasourcePool::toString() {
    QoreStringNode* str = new QoreStringNode;

    SafeLocker sl((QoreThreadLock *)this);
    {
        // in a child process created with fork(), the connections of the parent are given up first
        // (a transaction of the parent is raised by the next action that uses a connection)
        forkCheckUnlocked(nullptr, QoreDbiForkCheck::Defer);
    }
    str->sprintf("this: %p, min: %d, max: %d, cmax: %d, wait_count: %d, thread_map = (", this, min, max, cmax, wait_count);
    if (const thread_use_t* tm = tmap.peek()) {
        for (const auto& i : *tm) {
            str->sprintf("tid %d: %d, ", i.first, i.second);
        }
        if (!tm->empty()) {
            str->terminate(str->strlen() - 2);
        }
    }

    str->sprintf("), free_list = (");
    if (const free_list_t* fl = free_list.peek()) {
        for (int i : *fl) {
            str->sprintf("%d, ", i);
        }
        if (!fl->empty()) {
            str->terminate(str->strlen() - 2);
        }
    }
    sl.unlock();
    str->concat(')');
    return str;
}

unsigned DatasourcePool::getMin() const {
    return min;
}

unsigned DatasourcePool::getMax() const {
    return max;
}

QoreStringNode* DatasourcePool::getPendingUsername() const {
    // depends on static configuration, can be called disconnected
    return first_ds->getPendingUsername();
}

QoreStringNode* DatasourcePool::getPendingPassword() const {
    // depends on static configuration, can be called disconnected
    return first_ds->getPendingPassword();
}

QoreStringNode* DatasourcePool::getPendingDBName() const {
    // depends on static configuration, can be called disconnected
    return first_ds->getPendingDBName();
}

QoreStringNode* DatasourcePool::getPendingDBEncoding() const {
    // depends on static configuration, can be called disconnected
    return first_ds->getPendingDBEncoding();
}

QoreStringNode* DatasourcePool::getPendingHostName() const {
    // depends on static configuration, can be called disconnected
    return first_ds->getPendingHostName();
}

int DatasourcePool::getPendingPort() const {
    // depends on static configuration, can be called disconnected
    return first_ds->getPendingPort();
}

void DatasourcePool::appendMaskedPendingDesc(QoreString& str) const {
    // depends on static configuration, can be called disconnected
    q_ds_append_masked_pending(str, *first_ds);
}

const QoreEncoding* DatasourcePool::getQoreEncoding() const {
    // depends on static configuration, can be called disconnected
    return first_ds->getQoreEncoding();
}

bool DatasourcePool::inTransaction() {
    int tid = q_gettid();
    AutoLocker al((QoreThreadLock*)this);
    {
        // in a child process created with fork(), the connections of the parent are given up first
        // (a transaction of the parent is raised by the next action that uses a connection)
        forkCheckUnlocked(nullptr, QoreDbiForkCheck::Defer);
    }
    thread_use_t* tm = tmap.peek();
    if (tm && tm->find(tid) != tm->end()) {
        return true;
    }
    // a thread that holds no connection runs no mutation observer of one
    return qore_thread_has_lost_transaction(identity);
}

QoreHashNode* DatasourcePool::getConfigHash(ExceptionSink* xsink) {
    QoreHashNode* h;
    {
        DatasourcePoolActionHelper dpah(*this, xsink);
        if (!dpah)
            return nullptr;

        h = dpah->getConfigHash();
    }

    // add min and max options
    QoreHashNode* opt = h->getKeyValue("options").get<QoreHashNode>();
    if (!opt) {
        opt = new QoreHashNode(autoTypeInfo);
        h->setKeyValue("options", opt, nullptr);
    }
    opt->setKeyValue("min", min, nullptr);
    opt->setKeyValue("max", max, nullptr);
    if (idle_timeout_ms) {
        opt->setKeyValue("idle_timeout_ms", idle_timeout_ms, nullptr);
    }

    return h;
}

QoreStringNode* DatasourcePool::getConfigString(ExceptionSink* xsink) {
    QoreStringNode* str;
    {
        DatasourcePoolActionHelper dpah(*this, xsink);
        if (!dpah)
            return 0;

        str = dpah->getConfigString();
    }

    // add min, max, and optional idle_timeout_ms options
    QoreStringMaker mm(",min=%d,max=%d", min, max);
    if (idle_timeout_ms) {
        mm.sprintf(",idle_timeout_ms=" QLLD, idle_timeout_ms);
    }
    if ((*str)[str->size() - 1] == '}')
        str->splice(str->size() - 1, 0, mm, xsink);
    else
        str->sprintf("{%s}", mm.getBuffer() + 1);

    return str;
}

void DatasourcePool::clearWarningCallback(ExceptionSink* xsink) {
    ResolvedCallReferenceNode* old_wc = nullptr;
    QoreValue old_cb_arg;
    {
        AutoLocker al((QoreThreadLock*)this);
        AutoLocker vl(values_m);
        if (warning_callback) {
            old_wc = warning_callback;
            old_cb_arg = callback_arg;
            warning_callback = nullptr;
            callback_arg = QoreValue();
            tl_warning_ms = 0;
        }
    }
    if (old_wc) {
        old_cb_arg.discard(xsink);
        old_wc->deref(xsink);
    }
}

void DatasourcePool::setWarningCallback(int64 warning_ms, ResolvedCallReferenceNode* cb, QoreValue arg, ExceptionSink* xsink) {
    if (warning_ms <= 0) {
        xsink->raiseException("DATASOURCEPOOL-SETWARNINGCALLBACK-ERROR", "DatasourcePool::setWarningCallback() warning ms argument: " QLLD " must be greater than zero; to clear, call DatasourcePool::clearWarningCallback() with no arguments", warning_ms);
        return;
    }
    ResolvedCallReferenceNode* old_wc = nullptr;
    QoreValue old_cb_arg;
    {
        AutoLocker al((QoreThreadLock*)this);
        AutoLocker vl(values_m);
        old_wc = warning_callback;
        old_cb_arg = callback_arg;
        warning_callback = cb;
        tl_warning_ms = warning_ms;
        callback_arg = arg;
    }
    if (old_wc) {
        old_wc->deref(xsink);
        old_cb_arg.discard(xsink);
    }
}

QoreHashNode* DatasourcePool::getUsageInfo() const {
    AutoLocker al((QoreThreadLock*)this);
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    if (warning_callback) {
        h->setKeyValue("callback", warning_callback->refRefSelf(), nullptr);
        h->setKeyValue("arg", callback_arg.refSelf(), nullptr);
        h->setKeyValue("timeout", tl_warning_ms, nullptr);
    }
    h->setKeyValue("wait_max", wait_max, nullptr);
    h->setKeyValue("stats_reqs", stats_reqs, nullptr);
    h->setKeyValue("stats_hits", stats_hits, nullptr);
    unsigned open_conns = 0;
    if (fork_generation == qore_fork_get_generation()) {
        for (unsigned i = 0; i < cmax; ++i) {
            if (tid_list[i] != REAPER_TID && pool[i]->isOpen()) {
                ++open_conns;
            }
        }
    }
    h->setKeyValue("idle_timeout_ms", idle_timeout_ms, nullptr);
    h->setKeyValue("open_connections", static_cast<int64>(open_conns), nullptr);
    return h.release();
}

void DatasourcePool::setEventQueue(Queue* q, QoreValue arg, ExceptionSink* xsink) {
    AutoLocker al((QoreThreadLock*)this);

    // assign to all datasources
    bool first = true;
    for (unsigned i = 0; i < cmax; ++i) {
        if (first) {
            pool[i]->setEventQueue(q, arg, xsink);
            first = false;
        }
        else
            pool[i]->setEventQueue(q ? q->queueRefSelf() : nullptr, arg.refSelf(), xsink);
    }

    // the configuration keeps its own references; the ones passed in went to the first connection
    Queue* old_q = nullptr;
    QoreValue old_arg;
    {
        AutoLocker vl(values_m);
        config.swapQueue(q ? q->queueRefSelf() : nullptr, arg.refSelf(), old_q, old_arg);
    }
    if (old_q) {
        old_q->deref(xsink);
    }
    old_arg.discard(xsink);
}

bool DatasourceConfig::appendValuesForCheck(QoreListNode& rv, ExceptionSink* xsink) const {
    if (opts) {
        rv.push(opts->refSelf(), nullptr);
    }
    if (arg) {
        rv.push(arg.refSelf(), nullptr);
    }
    // the contents of the queue are not marked, as those of any queue (qore#7882)
    if (q && !qore_private_data_visit_marks()) {
        ReferenceHolder<QoreListNode> qv(qore_queue_check_values(q), xsink);
        if (!qv) {
            return false;
        }
        ConstListIterator i(*qv);
        while (i.next()) {
            rv.push(i.getReferencedValue(), nullptr);
        }
    }
    // also the observers that the pool inherits; the object that a registration walk reads is recorded in each
    // context, so that a change made through another object that shares or is the original of one is checked against
    // it (qore#6948).  The walk of a registration gives the pool its context if it has none yet (with values_m held,
    // see DatasourcePool::getValuesForCheck()), so that a context that a copy made later shares is one in which it is
    // recorded
    QoreObject* guard = qore_private_data_visit_object();
    SqlMutationContext* ctx = guard ? const_cast<DatasourceConfig*>(this)->getOrCreateMutationContext()
        : getMutationContext();
    if (ctx && !ctx->appendValuesForCheck(rv, guard)) {
        return false;
    }
    return true;
}

QoreListNode* DatasourcePool::getValuesForCheck() const {
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    // Consistent with #8061: read visitor fields under dedicated leaf lock values_m instead of the main pool lock,
    // so registrations succeed even while another thread or the same thread holds the pool lock.
    // Lock order: pool lock -> values_m -> Queue::l / SqlMutationContext::m.
    // declared before the lock, so that a list that is not returned is released after values_m is unlocked: the
    // last reference to a value that it holds (a queue element popped meanwhile) can run a destructor
    ReferenceHolder<QoreListNode> rv(&xs);
    AutoLocker vl(values_m);
    try {
        rv = new QoreListNode(autoTypeInfo);
        if (warning_callback) {
            rv->push(warning_callback->refSelf(), nullptr);
        }
        if (callback_arg) {
            rv->push(callback_arg.refSelf(), nullptr);
        }
        if (!config.appendValuesForCheck(**rv, &xs)) {
            return nullptr;
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        return nullptr;
    }
}

QoreListNode* qore_datasource_pool_check_values(AbstractPrivateData* pd) {
    return static_cast<DatasourcePool*>(pd)->getValuesForCheck();
}

SqlMutationContext* DatasourcePool::getOrCreateMutationContext() {
    // must be called with the pool lock held
    SqlMutationContext* mctx;
    if (mctx_shared && (mctx = config.getMutationContext())) {
        return mctx;
    }
    // a context that the registration walk of the pool created is not shared with the connections yet (qore#6948)
    {
        AutoLocker vl(values_m);
        mctx = config.getOrCreateMutationContext();
    }
    // fan out to the connections that already exist; connections created later inherit the context
    // from the config in DatasourceConfig::get()
    ExceptionSink xsink;
    for (unsigned i = 0; i < cmax; ++i) {
        qore_datasource_ops(pool[i]).setMutationContext(mctx->refSelf(), &xsink);
    }
    assert(!xsink);
    mctx_shared = true;
    return mctx;
}

void DatasourcePool::setMutationObserver(ResolvedCallReferenceNode* observer, int64 event_mask, QoreValue arg,
        ExceptionSink* xsink) {
    AutoLocker al((QoreThreadLock*)this);
    getOrCreateMutationContext()->setObserver(observer, event_mask, arg, xsink);
}

#ifdef DEBUG
void DatasourcePool::dbgArmConnectionAbort(const char* op_id, int when, bool observer_statement) {
    SqlMutationContext* mctx;
    {
        AutoLocker al((QoreThreadLock*)this);
        mctx = getOrCreateMutationContext();
    }
    mctx->dbgArmFault(op_id, when, observer_statement);
}

bool DatasourcePool::dbgWaitForWaiters(unsigned count, int timeout_ms) {
    AutoLocker al((QoreThreadLock*)this);
    while (wait_count < count) {
        // a waiting thread releases the pool lock in its wait, and signals after counting itself with it held
        if (dbg_waiter_cond.wait((QoreThreadLock*)this, timeout_ms)) {
            return wait_count >= count;
        }
    }
    return true;
}

void DatasourcePool::dbgAddNextWait(int64 us) {
    AutoLocker al((QoreThreadLock*)this);
    dbg_next_wait_us = us;
}

void DatasourcePool::dbgGetStorage(unsigned& cap, unsigned& connections) const {
    AutoLocker al((QoreThreadLock*)const_cast<DatasourcePool*>(this));
    cap = capacity;
    connections = cmax;
}

void DatasourcePool::dbgFailNextStorageGrowth() {
    AutoLocker al((QoreThreadLock*)this);
    dbg_fail_storage_growth = true;
}

QoreHashNode* DatasourcePool::dbgIdleInfo() const {
    AutoLocker al((QoreThreadLock*)const_cast<DatasourcePool*>(this));
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    h->setKeyValue("reaper_running", reaper_running, nullptr);
    h->setKeyValue("idle_closed", dbg_idle_closed, nullptr);
    h->setKeyValue("reaper_no_program", dbg_reaper_no_program, nullptr);
    h->setKeyValue("reaper_no_sandbox", dbg_reaper_no_sandbox, nullptr);
    return h.release();
}

bool DatasourcePool::dbgIdleWait(int what, int64 arg, int timeout_ms) {
    AutoLocker al((QoreThreadLock*)this);
    const int64 deadline_us = q_get_monotonic_us() + static_cast<int64>(timeout_ms) * 1000;
    auto ready = [&]() {
        if (what == 0) {
            return dbg_idle_closed >= arg;
        }
        return what == 1 ? dbg_idle_closing : reaper_stop;
    };
    while (!ready()) {
        int64 rem_us = deadline_us - q_get_monotonic_us();
        if (rem_us <= 0) {
            return false;
        }
        dbg_idle_cond.wait2((QoreThreadLock*)this, (rem_us + 999) / 1000);
    }
    return true;
}

void DatasourcePool::dbgIdleCtrl(int op, int64 arg) {
    AutoLocker al((QoreThreadLock*)this);
    if (op == 0) {
        dbg_pause_idle_close = static_cast<int>(arg);
        dbg_idle_cond.broadcast();
    } else if (op == 1) {
        dbg_fail_reaper_start = (arg != 0);
    } else if (op == 2 && last_released_us) {
        for (unsigned i = 0; i < cmax; ++i) {
            if (last_released_us[i]) {
                last_released_us[i] -= arg;
            }
        }
    }
}
#endif

void DatasourcePool::clearMutationObserver(ExceptionSink* xsink) {
    AutoLocker al((QoreThreadLock*)this);
    SqlMutationContext* mctx = config.getMutationContext();
    if (mctx) {
        mctx->clearObserver(xsink);
    }
}

bool DatasourcePool::hasMutationObserver() const {
    AutoLocker al((QoreThreadLock*)const_cast<DatasourcePool*>(this));
    SqlMutationContext* mctx = config.getMutationContext();
    return mctx && mctx->hasObserver();
}

int DatasourcePool::pushMutationDeclaration(const QoreHashNode* info, ExceptionSink* xsink) {
    SqlMutationDeclarationScope scope;
    return pushMutationDeclaration(info, scope, nullptr, xsink);
}

int DatasourcePool::popMutationDeclaration(ExceptionSink* xsink) {
    SqlMutationDeclarationScope scope;
    return popMutationDeclaration(scope, nullptr, xsink);
}

int DatasourcePool::pushMutationDeclaration(const QoreHashNode* info, SqlMutationDeclarationScope& scope,
        SqlMutationDeclarationTicket* ticket, ExceptionSink* xsink) {
    SqlMutationContext* mctx;
    {
        AutoLocker al((QoreThreadLock*)this);
        mctx = getOrCreateMutationContext();
    }
    return mctx->pushDeclaration(info, scope, ticket, xsink);
}

int DatasourcePool::popMutationDeclaration(const SqlMutationDeclarationScope& scope,
        SqlMutationDeclarationTicket* ticket, ExceptionSink* xsink) {
    SqlMutationContext* mctx;
    {
        AutoLocker al((QoreThreadLock*)this);
        mctx = config.getMutationContext();
    }
    if (!mctx) {
        // a declaration object whose entry was removed with the context
        if (ticket) {
            return 0;
        }
        xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "there is no active mutation declaration in this thread "
            "to remove");
        return -1;
    }
    return mctx->popDeclaration(scope, ticket, xsink);
}

QoreHashNode* DatasourcePool::getMutationDeclaration() const {
    SqlMutationContext* mctx;
    {
        AutoLocker al((QoreThreadLock*)const_cast<DatasourcePool*>(this));
        mctx = config.getMutationContext();
    }
    return mctx ? mctx->getDeclaration() : nullptr;
}

// NOTE: the stream methods acquire and hold the connection (DAH_ACQUIRE) rather than borrowing it
// temporarily, because the declared size of a stream is per-connection state; a temporary
// acquisition could report progress for a stream on a different connection than the one it was
// started on.  The connection is released by the caller's commit or rollback, as with exec().  An
// observer that refuses the begin leaves no stream, and progress or an end that is reported without
// a begin has no stream either: a connection allocated for such a call is released with it.
int DatasourcePool::reportMutationStreamBegin(int64 declared_bytes, ExceptionSink* xsink) {
    DatasourcePoolActionHelper dpah(*this, xsink, DAH_ACQUIRE);
    if (!dpah) {
        return -1;
    }
    const int rc = dpah->reportMutationStreamBegin(declared_bytes, xsink);
    if (!rc) {
        // the stream belongs to the connection until its end
        dpah.holdConnection();
    }
    return rc;
}

int DatasourcePool::reportMutationStreamProgress(int64 consumed_bytes, ExceptionSink* xsink) {
    DatasourcePoolActionHelper dpah(*this, xsink, DAH_ACQUIRE);
    if (!dpah) {
        return -1;
    }
    return dpah->reportMutationStreamProgress(consumed_bytes, xsink);
}

int DatasourcePool::reportMutationStreamEnd(int64 consumed_bytes, bool ok, ExceptionSink* xsink) {
    DatasourcePoolActionHelper dpah(*this, xsink, DAH_ACQUIRE);
    if (!dpah) {
        return -1;
    }
    return dpah->reportMutationStreamEnd(consumed_bytes, ok, xsink);
}

QoreListNode* DatasourcePool::getCapabilityList() const {
    // depends on the driver, can be called disconnected
    return first_ds->getCapabilityList();
}

int DatasourcePool::getCapabilities() const {
    // depends on the driver, can be called disconnected
    return first_ds->getCapabilities();
}
