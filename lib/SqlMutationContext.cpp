/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    SqlMutationContext.cpp

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Datasource/pool-scoped structured mutation observer support; see
    design/datasource-mutation-observer.md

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

#include "qore/intern/SqlMutationContext.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreException.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include "qore/intern/QoreThreadList.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreObjectIntern.h"

#include <cstdio>
#include <mutex>

constinit thread_local SqlMutationDeclarationTicket* sql_mutation_declaration_ticket = nullptr;

SqlMutationDeclarationScope::SqlMutationDeclarationScope(const QoreObject& obj) : receiver(&obj) {
    if (qore_caller_owns_object(obj)) {
        return;
    }
    // the sandbox of the calling code, as an object that it created now would record it, without the provenance of
    // the object, which names the code that created it, not the code that calls it: a declaration that other code
    // pushes on an object of a tenant would otherwise describe the operations of that tenant's code; a context
    // without a sandbox, which describes the operations of no sandboxed code, if the frames cannot be told apart:
    // fails closed (qore#9040)
    sandbox = qore_capture_receiver_caller_sandbox(obj);
}

SqlMutationDeclarationScope::~SqlMutationDeclarationScope() {
    if (sandbox) {
        sandbox->deref();
    }
}

QoreSandboxContext* SqlMutationDeclarationScope::refSandbox() const {
    if (sandbox) {
        sandbox->ref();
    }
    return sandbox;
}

bool SqlMutationContext::visibleToCaller(const DeclEntry& e) {
    // a declaration of the owner describes the operations of every code on the thread; one of other code only those
    // of the code of its sandbox, compared without the provenance of the datasource or pool whose builtin method
    // runs, which names the code that created it (qore#9040)
    return !e.sandbox || qore_receiver_caller_created(e.sandbox, nullptr);
}

void SqlMutationContext::releaseEntries(std::vector<DeclEntry>& v, ExceptionSink* xsink) {
    for (DeclEntry& e : v) {
        e.decl->deref(xsink);
        if (e.sandbox) {
            e.sandbox->deref();
        }
    }
    v.clear();
}

QoreHashNode* SqlMutationContext::selectVisible(std::vector<DeclEntry>& v) {
    QoreHashNode* rv = nullptr;
    for (std::vector<DeclEntry>::reverse_iterator i = v.rbegin(), e = v.rend(); i != e; ++i) {
        if (visibleToCaller(*i)) {
            rv = i->decl->hashRefSelf();
            break;
        }
    }
    ExceptionSink xsink;
    releaseEntries(v, &xsink);
    // hashes of declarations hold no objects
    assert(!xsink);
    return rv;
}

int64 SqlMutationEvent::getMaskBit() const {
    switch (event) {
        case SQL_MUTATION_EVENT_TX_BEGIN:
        case SQL_MUTATION_EVENT_OUTCOME:
            return SQL_MUTATION_MASK_TX;

        case SQL_MUTATION_EVENT_STREAM_BEGIN:
        case SQL_MUTATION_EVENT_STREAM_PROGRESS:
        case SQL_MUTATION_EVENT_STREAM_END:
            return SQL_MUTATION_MASK_STREAM;

        case SQL_MUTATION_EVENT_PRE_EXEC:
        case SQL_MUTATION_EVENT_POST_EXEC:
            return stmt_class == SQL_STMT_CLASS_READ ? SQL_MUTATION_MASK_READ : SQL_MUTATION_MASK_EXEC;

        default:
            break;
    }
    assert(false);
    return 0;
}

SqlMutationContext::~SqlMutationContext() {
    assert(!observer);
    assert(!observer_arg);
    for (Guard& g : guards) {
        g.obj->tDeref();
    }
#ifdef DEBUG
    for (auto& i : tmap) {
        assert(i.second.decls.empty());
        assert(!i.second.depth);
    }
#endif
}

#ifdef DEBUG
//! the code that the next guarded change of a mutation context of the thread runs after its check (tests, qore#6948)
static constinit thread_local ResolvedCallReferenceNode* qore_dbg_mutation_guard_hook = nullptr;

namespace {
//! releases a hook that the thread set and no change used when the thread ends (qore#6948)
void qore_dbg_release_mutation_guard_hook(void*) {
    qore_dbg_set_mutation_guard_hook(nullptr);
}
}

void qore_dbg_set_mutation_guard_hook(ResolvedCallReferenceNode* hook) {
    // registered once, when a test sets a hook first
    static std::once_flag cleanup_once;
    if (hook) {
        std::call_once(cleanup_once, [] () {
            tclist.push(qore_dbg_release_mutation_guard_hook, nullptr);
        });
    }
    if (qore_dbg_mutation_guard_hook) {
        ExceptionSink xsink;
        qore_dbg_mutation_guard_hook->deref(&xsink);
        xsink.clear();
    }
    qore_dbg_mutation_guard_hook = hook;
}

int qore_dbg_run_mutation_guard_hook(ExceptionSink* xsink) {
    if (!qore_dbg_mutation_guard_hook) {
        return 0;
    }
    ReferenceHolder<ResolvedCallReferenceNode> hook(qore_dbg_mutation_guard_hook, xsink);
    qore_dbg_mutation_guard_hook = nullptr;
    hook->execValue(nullptr, xsink).discard(xsink);
    return *xsink ? -1 : 0;
}
#endif

bool SqlMutationContext::addGuardLocked(QoreObject* guard, bool own, std::vector<QoreObject*>& dead) const {
    for (Guard& g : guards) {
        if (g.obj == guard) {
            // an object recorded as one that inherits the context that shares it now cannot be: a context is the own
            // context of the objects that it was made for only; kept as recorded
            return true;
        }
    }
    if (guards.size() >= guard_prune_at) {
        // the objects that were deleted are removed first: a long-lived context that the walks of many short-lived
        // objects read would otherwise keep them all, and every change of it would check them all (qore#6948); a
        // change checked before keeps its own references to the objects that it checks (SqlMutationGuardedChange)
        size_t n = 0;
        for (const Guard& g : guards) {
            if (!g.obj->isValid()) {
                ++n;
            }
        }
        if (n) {
            try {
                dead.reserve(dead.size() + n);
            } catch (const std::bad_alloc&) {
                return false;
            }
            // no allocation below: an object deleted since it was counted is kept for the next pass
            size_t j = 0;
            for (size_t i = 0, e = guards.size(); i < e; ++i) {
                if (dead.size() < dead.capacity() && !guards[i].obj->isValid()) {
                    dead.push_back(guards[i].obj);
                    continue;
                }
                if (i != j) {
                    guards[j] = guards[i];
                }
                ++j;
            }
            guards.resize(j);
        }
        // the next pass runs when the list has doubled: the cost of the passes stays linear in the additions
        guard_prune_at = std::max<size_t>(16, guards.size() * 2);
    }
    try {
        guards.push_back(Guard{guard, own});
    } catch (const std::bad_alloc&) {
        return false;
    }
    guard->tRef();
    ++guard_gen;
    return true;
}

bool SqlMutationContext::appendValuesForCheck(QoreListNode& rv, QoreObject* guard) const {
    // the references of the deleted objects that the contexts drop, released after their locks, also when an
    // exception (std::bad_alloc) ends the walk
    struct DeadObjects {
        std::vector<QoreObject*> objs;
        ~DeadObjects() {
            for (QoreObject* o : objs) {
                o->tDeref();
            }
        }
    } dead;
    bool rc = true;
    // the chain of inherited contexts is walked in a loop: it can be of any length (qore#9040)
    for (const SqlMutationContext* c = this; c; c = c->inherited) {
        // Leaf lock, never held while invoking observer callbacks; wait on it so concurrent queries do not refuse.
        AutoLocker al(c->m);
        // the object is recorded before the values are read, with the lock held: a change that is made after the
        // read is checked against it (SqlMutationGuardedChange)
        if (guard && !c->addGuardLocked(guard, c == this, dead.objs)) {
            rc = false;
            break;
        }
        if (c->observer) {
            rv.push(c->observer->refRefSelf(), nullptr);
        }
        if (c->observer_arg) {
            rv.push(c->observer_arg.refSelf(), nullptr);
        }
    }
    return rc;
}

//! the guarded change of the mutation context of an object that the thread makes now, if any (qore#6948)
static constinit thread_local SqlMutationGuardedChange* qore_sql_mutation_guarded_scope = nullptr;

SqlMutationGuardedChange::SqlMutationGuardedChange(bool declaration) : prev(qore_sql_mutation_guarded_scope),
        declaration(declaration) {
    qore_sql_mutation_guarded_scope = this;
}

SqlMutationGuardedChange::~SqlMutationGuardedChange() {
    qore_sql_mutation_guarded_scope = prev;
    for (QoreObject* o : objs) {
        o->tDeref();
    }
}

int SqlMutationGuardedChange::check(const QoreObject* self, const SqlMutationContext* c, const QoreListNode* args,
        const char* what, ExceptionSink* xsink) {
    assert(!checked);
    checked = true;
    ctx = c;
    if (c) {
        AutoLocker al(c->m);
        gen = c->guard_gen;
        try {
            objs.reserve(c->guards.size());
            was.reserve(c->guards.size());
        } catch (const std::bad_alloc&) {
            qore_raise_allocation_failure(xsink, what);
            return -1;
        }
        for (const SqlMutationContext::Guard& g : c->guards) {
            // the declarations of a context reach only the objects that share it
            if (g.obj == self || (declaration && !g.own)) {
                continue;
            }
            g.obj->tRef();
            objs.push_back(g.obj);
        }
    }
    // checked without the lock: the check of a store marks the values of code that no sandbox governs
    for (QoreObject* o : objs) {
        bool reg = qore_object_is_registered(o);
        was.push_back(reg);
        if (reg && qore_registered_object_store_args(o, args, what, xsink)) {
            return -1;
        }
    }
    return 0;
}

bool SqlMutationGuardedChange::staleLocked(const SqlMutationContext* c) {
    SqlMutationGuardedChange* gc = qore_sql_mutation_guarded_scope;
    // the first change of a context in the scope is the guarded one: a change that it causes (the release of the
    // values that it replaces) is not
    if (!gc || !gc->checked || gc->consumed || (gc->ctx && gc->ctx != c)) {
        return false;
    }
    gc->consumed = true;
    if (c->guard_gen != (gc->ctx ? gc->gen : 0)) {
        // an object was recorded in the context after the check (also in one made or shared since: the object had no
        // context then)
        gc->is_stale = true;
        return true;
    }
    for (size_t i = 0, e = gc->objs.size(); i < e; ++i) {
        if (!gc->was[i] && qore_object_is_registered(gc->objs[i])) {
            gc->is_stale = true;
            return true;
        }
    }
    return false;
}

void SqlMutationContext::deref(ExceptionSink* xsink) {
    // the contexts that this one inherits from are released in a loop, not recursively: a chain of inherited contexts
    // can be as long as the code that makes new objects from new objects wants (qore#9040)
    SqlMutationContext* ctx = this;
    while (ctx && ctx->refs.ROdereference()) {
        // clear any observer and any remaining declarations before deleting
        ctx->clearObserverIntern(xsink);
        {
            AutoLocker al(ctx->m);
            for (auto& i : ctx->tmap) {
                releaseEntries(i.second.decls, xsink);
                i.second.depth = 0;
            }
            ctx->tmap.clear();
            ctx->decl_active.store(false, std::memory_order_relaxed);
        }
        SqlMutationContext* next = ctx->inherited;
        delete ctx;
        ctx = next;
    }
}

void SqlMutationContext::setObserver(ResolvedCallReferenceNode* cb, int64 mask, QoreValue arg,
        ExceptionSink* xsink) {
    assert(cb);
    ReferenceHolder<ResolvedCallReferenceNode> old_cb(xsink);
    ValueHolder old_arg(xsink);
    // the view of the code that registers the observer, which receives the driver exceptions (qore#9255)
    std::shared_ptr<const QoreReceiverLocationView> view;
    try {
        auto v = std::make_shared<QoreReceiverLocationView>();
        v->capture();
        view = std::move(v);
    } catch (const std::bad_alloc&) {
        // the callback and the argument were handed over: they are released
        old_cb = cb;
        old_arg = arg;
        qore_raise_allocation_failure(xsink, "Datasource::setMutationObserver()");
        return;
    }
    {
        AutoLocker al(m);
        // an object that reads the context was registered after the change was checked: not made, the caller checks
        // it again (qore#6948)
        if (SqlMutationGuardedChange::staleLocked(this)) {
            old_cb = cb;
            old_arg = arg;
            return;
        }
        old_cb = observer;
        old_arg = observer_arg;
        observer = cb;
        observer_arg = arg;
        // the view that it replaces is released after the lock
        observer_view.swap(view);
        event_mask.store(mask, std::memory_order_relaxed);
        observer_active.store(true, std::memory_order_relaxed);
    }
}

void SqlMutationContext::clearObserver(ExceptionSink* xsink) {
    {
        AutoLocker al(m);
        // an object that reads the context was registered after the change was checked: not made, the caller checks
        // it again (qore#6948)
        if (SqlMutationGuardedChange::staleLocked(this)) {
            return;
        }
    }
    clearObserverIntern(xsink);
}

void SqlMutationContext::clearObserverIntern(ExceptionSink* xsink) {
    ReferenceHolder<ResolvedCallReferenceNode> old_cb(xsink);
    ValueHolder old_arg(xsink);
    {
        AutoLocker al(m);
        if (!observer) {
            return;
        }
        old_cb = observer;
        old_arg = observer_arg;
        observer = nullptr;
        observer_arg = QoreValue();
        observer_view.reset();
        event_mask.store(0, std::memory_order_relaxed);
        observer_active.store(false, std::memory_order_relaxed);
    }
}

int SqlMutationContext::checkDeclaration(const QoreHashNode* info, ExceptionSink* xsink) {
    assert(info);

    bool exists = false;
    QoreValue v = info->getKeyValueExistence("op_id", exists);
    // note: the value can be held in inline short string storage, which has no QoreStringNode; the
    // data helper reports a non-string value as empty, which is the same outcome as before
    if (!exists || QoreStringDataHelper(v).empty()) {
        xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "the \"op_id\" key must be present and must be a "
            "non-empty string; it provides the stable operation identity that must survive a restartable "
            "transaction replay");
        return -1;
    }

    v = info->getKeyValueExistence("path_id", exists);
    // note: the value can be held in inline short string storage, which has no QoreStringNode; the
    // data helper reports a non-string value as empty, which is the same outcome as before
    if (!exists || QoreStringDataHelper(v).empty()) {
        xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "the \"path_id\" key must be present and must be a "
            "non-empty string; it identifies the reviewed managed path issuing the operation");
        return -1;
    }

    int64 effect = info->getKeyValue("effect").getAsBigInt();
    if (effect != SQL_MUTATION_EFFECT_NONE && effect != SQL_MUTATION_EFFECT_MAY_GROW
        && effect != SQL_MUTATION_EFFECT_RECLAIM_ONLY) {
        xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "the \"effect\" key has invalid value " QLLD "; expecting "
            "SQL_MUTATION_EFFECT_NONE (%d), SQL_MUTATION_EFFECT_MAY_GROW (%d), or SQL_MUTATION_EFFECT_RECLAIM_ONLY "
            "(%d)", effect, SQL_MUTATION_EFFECT_NONE, SQL_MUTATION_EFFECT_MAY_GROW,
            SQL_MUTATION_EFFECT_RECLAIM_ONLY);
        return -1;
    }

    v = info->getKeyValueExistence("max_growth_bytes", exists);
    if (exists && !v.isNothing()) {
        int64 mgb = v.getAsBigInt();
        if (mgb <= 0) {
            xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "the \"max_growth_bytes\" key has invalid value "
                QLLD "; when present it must be a positive number of bytes", mgb);
            return -1;
        }
        if (effect != SQL_MUTATION_EFFECT_MAY_GROW) {
            xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "the \"max_growth_bytes\" key can only be used with "
                "\"effect\" = SQL_MUTATION_EFFECT_MAY_GROW (%d); got %d", SQL_MUTATION_EFFECT_MAY_GROW, (int)effect);
            return -1;
        }
    }

    v = info->getKeyValueExistence("reclaim_audit_id", exists);
    if (exists && !v.isNothing()) {
        // note: the value can be held in inline short string storage, which has no QoreStringNode
        if (QoreStringDataHelper(v).empty()) {
            xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "the \"reclaim_audit_id\" key must be a non-empty "
                "string when present");
            return -1;
        }
        if (effect != SQL_MUTATION_EFFECT_RECLAIM_ONLY) {
            xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "the \"reclaim_audit_id\" key can only be used with "
                "\"effect\" = SQL_MUTATION_EFFECT_RECLAIM_ONLY (%d); got %d", SQL_MUTATION_EFFECT_RECLAIM_ONLY,
                (int)effect);
            return -1;
        }
    }

    v = info->getKeyValueExistence("attempt", exists);
    if (exists && !v.isNothing()) {
        int64 attempt = v.getAsBigInt();
        if (attempt < 1) {
            xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "the \"attempt\" key has invalid value " QLLD "; when "
                "present it must be >= 1", attempt);
            return -1;
        }
    }

    return 0;
}

int SqlMutationContext::pushDeclaration(const QoreHashNode* info, SqlMutationDeclarationScope& scope,
        SqlMutationDeclarationTicket* ticket, ExceptionSink* xsink) {
    assert(info);
    assert(xsink);

    if (checkDeclaration(info, xsink)) {
        return -1;
    }

    // store the declaration as a SqlMutationInfo-typed hash so that observers always see the
    // declared type, even when the caller passed a plain hash
    ReferenceHolder<QoreHashNode> decl(xsink);
    if (info->getHashDecl() == hashdeclSqlMutationInfo) {
        decl = info->hashRefSelf();
    } else {
        decl = typed_hash_decl_private::get(*hashdeclSqlMutationInfo)->newHash(info, true, xsink);
        if (*xsink) {
            return -1;
        }
    }

    int tid = q_gettid();
    ThreadState* ts;
    {
        AutoLocker al(m);
        // an object that shares the context was registered after the declaration was checked: not pushed, the caller
        // checks it again (qore#6948)
        if (SqlMutationGuardedChange::staleLocked(this)) {
            return 0;
        }
        ts = &tmap[tid];
        // room is made before the sandbox reference is taken, so that the entry cannot leak it
        if (ts->decls.size() == ts->decls.capacity()) {
            ts->decls.reserve(ts->decls.empty() ? 4 : ts->decls.size() * 2);
        }
        int64 id = ++decl_counter;
        ts->decls.push_back(DeclEntry{decl.release(), id, scope.refSandbox()});
        decl_active.store(true, std::memory_order_relaxed);
        if (ticket) {
            ticket->id = id;
            ticket->tid = tid;
        }
    }
    return 0;
}

int SqlMutationContext::popDeclaration(const SqlMutationDeclarationScope& scope, SqlMutationDeclarationTicket* ticket,
        ExceptionSink* xsink) {
    assert(xsink);

    // the entries removed, released without the lock held: usually one, which needs no allocation
    DeclEntry removed_one{nullptr, 0, nullptr};
    std::vector<DeclEntry> removed;
    bool sandbox_match = false;
    // the innermost declaration of the sandbox of the calling code is looked for among copies of the entries, without
    // the lock held, as the sandboxes are compared (qore#9040)
    int64 id = 0;
    int tid = q_gettid();
    // the thread whose declaration stack the entry is on, if the object that pushed it is destroyed in another thread
    int foreign_tid = 0;
    if (ticket) {
        id = ticket->id;
        // the entry is not pushed any more: removed with the declaration of the owner that it was left pushed in
        if (!id) {
            return 0;
        }
        // the entry is on the stack of the thread that pushed it, which it is removed from, also if the object that
        // pushed it is destroyed in another thread, which is an error (qore#9040)
        if (ticket->tid != tid) {
            foreign_tid = ticket->tid;
            tid = foreign_tid;
        }
    } else if (!scope.isOwner()) {
        std::vector<DeclEntry> copies;
        {
            AutoLocker al(m);
            tmap_t::iterator i = tmap.find(tid);
            if (i != tmap.end()) {
                copies.reserve(i->second.decls.size());
                for (DeclEntry& e : i->second.decls) {
                    if (e.sandbox) {
                        e.decl->ref();
                        e.sandbox->ref();
                        copies.push_back(e);
                    }
                }
            }
        }
        for (std::vector<DeclEntry>::reverse_iterator i = copies.rbegin(), e = copies.rend(); i != e; ++i) {
            // compared without the provenance of the object, as it was recorded (qore#9040)
            if (qore_receiver_caller_created(i->sandbox, scope.getReceiver())) {
                id = i->id;
                break;
            }
        }
        releaseEntries(copies, xsink);
        sandbox_match = true;
    }

    {
        AutoLocker al(m);
        tmap_t::iterator i = tmap.find(tid);
        if (i != tmap.end()) {
            ThreadState::decl_stack_t& decls = i->second.decls;
            ThreadState::decl_stack_t::iterator pos = decls.end();
            if (id) {
                for (ThreadState::decl_stack_t::iterator di = decls.begin(), de = decls.end(); di != de; ++di) {
                    if (di->id == id) {
                        pos = di;
                        break;
                    }
                }
            } else if (!sandbox_match) {
                // the owner removes its innermost declaration
                for (ThreadState::decl_stack_t::reverse_iterator di = decls.rbegin(), de = decls.rend(); di != de;
                        ++di) {
                    if (!di->sandbox) {
                        pos = (di + 1).base();
                        break;
                    }
                }
            }
            if (pos != decls.end()) {
                // the declarations of other code that were left pushed after a declaration of the owner end with it:
                // they were pushed in its scope (qore#9040)
                ThreadState::decl_stack_t::iterator end = pos + 1;
                if (!pos->sandbox) {
                    while (end != decls.end() && end->sandbox) {
                        ++end;
                    }
                }
                if (end - pos == 1) {
                    removed_one = *pos;
                } else {
                    removed.assign(pos, end);
                }
                decls.erase(pos, end);
                pruneThreadIntern(i);
            }
        }
    }
    if (ticket) {
        ticket->id = 0;
        // a declaration left pushed by other code and removed with the declaration of the owner
        if (!removed_one.decl && removed.empty()) {
            return 0;
        }
        // the declaration was removed from the stack of the thread that pushed it, so that it does not describe the
        // later operations of that thread; the object that pushed it was destroyed in another thread (qore#9040)
        if (foreign_tid) {
            xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "the SqlMutationDeclaration object that pushed the "
                "mutation declaration in thread %d was destroyed in thread %d; a declaration is removed in the thread "
                "that pushed it: the declaration was removed from the declarations of thread %d", foreign_tid,
                q_gettid(), foreign_tid);
        }
    }
    if (!removed_one.decl && removed.empty()) {
        xsink->raiseException(SQL_MUTATION_DECLARATION_ERR, "there is no active mutation declaration in this "
            "thread to remove");
        return -1;
    }
    if (removed_one.decl) {
        removed_one.decl->deref(xsink);
        if (removed_one.sandbox) {
            removed_one.sandbox->deref();
        }
    }
    releaseEntries(removed, xsink);
    return 0;
}

QoreHashNode* SqlMutationContext::getDeclaration() const {
    if (!decl_active.load(std::memory_order_relaxed)) {
        return nullptr;
    }
    int tid = q_gettid();
    std::vector<DeclEntry> copies;
    {
        AutoLocker al(m);
        tmap_t::const_iterator i = tmap.find(tid);
        if (i == tmap.end() || i->second.decls.empty()) {
            return nullptr;
        }
        const DeclEntry& top = i->second.decls.back();
        if (!top.sandbox) {
            return top.decl->hashRefSelf();
        }
        // the innermost declaration is one of code that does not own the object: the entries are copied, and the
        // sandboxes compared without the lock held (qore#9040)
        copies.reserve(i->second.decls.size());
        for (const DeclEntry& e : i->second.decls) {
            e.decl->ref();
            if (e.sandbox) {
                e.sandbox->ref();
            }
            copies.push_back(e);
        }
    }
    return selectVisible(copies);
}

//! process-wide counter used to give each context a stable, non-reused identity
/** the address of the context cannot be used for this, because addresses are reused after a
    context is destroyed, which would let two unrelated transactions share an identity
*/
static std::atomic<int64> sql_mutation_ctx_counter{0};

int64 SqlMutationContext::getContextId() const {
    int64 id = ctx_id.load(std::memory_order_relaxed);
    if (!id) {
        id = sql_mutation_ctx_counter.fetch_add(1, std::memory_order_relaxed) + 1;
        int64 expected = 0;
        if (!ctx_id.compare_exchange_strong(expected, id, std::memory_order_relaxed)) {
            id = expected;
        }
    }
    return id;
}

void SqlMutationContext::getNewTransactionId(std::string& tx_id) {
    int64 seq = tx_counter.fetch_add(1, std::memory_order_relaxed) + 1;
    char buf[64];
    // the context id is unique within the process and is never reused; the counter makes the
    // identity unique within the datasource or pool
    snprintf(buf, sizeof(buf), QLLD "." QLLD, getContextId(), seq);
    tx_id = buf;
}

#ifdef DEBUG
void SqlMutationContext::dbgArmFault(const char* op_id, int when, bool observer_statement) {
    AutoLocker al(m);
    if (when == SQL_MUTATION_FAULT_NONE || !op_id || !*op_id) {
        dbg_fault_op_id.clear();
        dbg_fault_when = SQL_MUTATION_FAULT_NONE;
        dbg_fault_observer = false;
        dbg_fault_armed.store(false, std::memory_order_relaxed);
        return;
    }
    dbg_fault_op_id = op_id;
    dbg_fault_when = when;
    dbg_fault_observer = observer_statement;
    dbg_fault_armed.store(true, std::memory_order_relaxed);
}

bool SqlMutationContext::dbgTakeArmedFault(const char* op_id, int when) {
    if (!op_id || !*op_id || when == SQL_MUTATION_FAULT_NONE
        || !dbg_fault_armed.load(std::memory_order_relaxed)) {
        return false;
    }
    AutoLocker al(m);
    // a statement that an observer callback issues in this thread is not the declared operation, though it runs under
    // its declaration: it takes only an arming made for an observer's statement, and the operation's own statement
    // only one that is not (issue #8358)
    tmap_t::const_iterator i = tmap.find(q_gettid());
    bool in_observer = i != tmap.end() && i->second.depth;
    if (in_observer != dbg_fault_observer) {
        return false;
    }
    // the arming is consumed only when the operation and the boundary both match: an operation
    // passes several boundaries, so consuming it on the operation alone would let an earlier
    // boundary silently swallow an arming meant for a later one
    if (dbg_fault_op_id != op_id || dbg_fault_when != when) {
        return false;
    }
    // one-shot: the arming is consumed by the boundary it matched
    dbg_fault_op_id.clear();
    dbg_fault_when = SQL_MUTATION_FAULT_NONE;
    dbg_fault_observer = false;
    dbg_fault_armed.store(false, std::memory_order_relaxed);
    return true;
}
#endif

int SqlMutationContext::dispatch(const SqlMutationEvent& ev, const Datasource& ds, ExceptionSink* xsink) {
    if (inherited) {
        // the observers of the contexts that this one inherits from observe its operations first, the one of the
        // object that the chain was made from first; an admission that one rejects is not offered to the next
        // (qore#9040).  The chain is walked in a loop, not recursively, as it can be of any length; the contexts are
        // kept alive by this one, which the caller holds
        std::vector<SqlMutationContext*> chain;
        try {
            for (SqlMutationContext* c = inherited; c; c = c->inherited) {
                // a context without an observer has nothing to deliver; one that is registered while the event is
                // delivered observes the next one
                if (c->observer_active.load(std::memory_order_relaxed)) {
                    chain.push_back(c);
                }
            }
        } catch (const std::bad_alloc&) {
            // fails closed: the operation is not admitted
            qore_raise_allocation_failure(xsink, "the inherited mutation observers of a datasource");
            return -1;
        }
        for (auto i = chain.rbegin(), e = chain.rend(); i != e; ++i) {
            if ((*i)->dispatchOwn(ev, ds, *this, xsink)) {
                return -1;
            }
        }
    }
    return dispatchOwn(ev, ds, *this, xsink);
}

int SqlMutationContext::dispatchOwn(const SqlMutationEvent& ev, const Datasource& ds,
        const SqlMutationContext& decls, ExceptionSink* xsink) {
    assert(xsink);

    // a datasource in a transaction that is deleted calls the observer: what its code releases and returns is deleted
    // at once, also the observer and its argument if they are removed during the call
    RObject::DestructorCodeHelper dch;
    ReferenceHolder<ResolvedCallReferenceNode> cb(xsink);
    ReferenceHolder<QoreHashNode> decl(xsink);
    ValueHolder arg(xsink);
    const int tid = q_gettid();
    std::shared_ptr<const QoreReceiverLocationView> view;
    bool select_decl = false;

    {
        AutoLocker al(m);
        if (!observer || !(event_mask.load(std::memory_order_relaxed) & ev.getMaskBit())) {
            return 0;
        }
        ThreadState& ts = tmap[tid];
        if (ts.depth) {
            // the operation was issued from inside an observer callback in this thread; suppress the
            // event so that an observer can query the same datasource without recursing.  The entry
            // cannot be pruned here: a non-zero depth is what keeps it alive.
            return 0;
        }
        if (&decls != this) {
            // the declarations of the object that inherits the observer of this context describe its operations:
            // selected below, without the lock held, which is not held while the lock of another context is taken
            // (qore#9040)
            select_decl = true;
        } else if (!ts.decls.empty()) {
            if (!ts.decls.back().sandbox) {
                decl = ts.decls.back().decl->hashRefSelf();
            } else {
                // the innermost declaration is one of code that does not own the object: selected below, without
                // the lock held (qore#9040)
                select_decl = true;
            }
        }
        ++ts.depth;
        cb = observer->refRefSelf();
        arg = observer_arg.refSelf();
        view = observer_view;
    }
    // set with the observer, always
    assert(view);

    // ensure the re-entrancy depth is always restored
    ON_BLOCK_EXIT_OBJ(*this, &SqlMutationContext::endDispatch, tid);

    if (select_decl) {
        decl = decls.getDeclaration();
    }

    ExceptionSink cb_xsink;

    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclSqlMutationEventInfo, &cb_xsink), &cb_xsink);
    if (cb_xsink) {
        xsink->assimilate(cb_xsink);
        return ev.isAdmission() ? -1 : 0;
    }

    qore_hash_private* ph = qore_hash_private::get(**h);
    ph->setKeyValueIntern("event", (int64)ev.event);
    ph->setKeyValueIntern("stmt_class", (int64)ev.stmt_class);
    ph->setKeyValueIntern("driver", new QoreStringNode(ds.getDriverName()));
    const char* str = ds.getDBName();
    if (str && *str) {
        ph->setKeyValueIntern("db", new QoreStringNode(str));
    }
    str = ds.getUsername();
    if (str && *str) {
        ph->setKeyValueIntern("user", new QoreStringNode(str));
    }
    ph->setKeyValueIntern("tid", (int64)tid);
    ph->setKeyValueIntern("tx_id", new QoreStringNode(ev.tx_id ? ev.tx_id : ""));
    ph->setKeyValueIntern("tx_seq", ev.tx_seq);
    ph->setKeyValueIntern("in_transaction", ev.in_transaction);
    ph->setKeyValueIntern("autocommit", ev.autocommit);
    ph->setKeyValueIntern("declared", (bool)decl);
    if (decl) {
        ph->setKeyValueIntern("info", decl.release());
    }
    if (ev.outcome) {
        ph->setKeyValueIntern("outcome", (int64)ev.outcome);
    }
    if (ev.replay_safe >= 0) {
        ph->setKeyValueIntern("replay_safe", (bool)ev.replay_safe);
    }
    if (ev.declared_bytes >= 0) {
        ph->setKeyValueIntern("declared_bytes", ev.declared_bytes);
    }
    if (ev.consumed_bytes >= 0) {
        ph->setKeyValueIntern("consumed_bytes", ev.consumed_bytes);
    }
    if (ev.driver_xsink && *ev.driver_xsink) {
        // the exception is read without being consumed; the driver outcome is not affected
        QoreException* e = qore_exception_sink_ops(ev.driver_xsink).getException();
        if (e) {
            // as the code that registered the observer sees it, not as the code that runs the SQL (qore#9255)
            try {
                ph->setKeyValueIntern("ex", e->makeExceptionObjectForReceiver(*view));
            } catch (const std::bad_alloc&) {
                qore_raise_allocation_failure(&cb_xsink, "SQL mutation observer event");
                xsink->assimilate(cb_xsink);
                return ev.isAdmission() ? -1 : 0;
            }
        }
    }
    ph->setKeyValueIntern("arg", arg.release());

    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &cb_xsink);
    args->push(h.release(), &cb_xsink);

    // the observer is always called with a clean ExceptionSink so that it never runs with an
    // exception already active, and so that a driver exception is always reported first
    ValueHolder rv(cb->invoke(*args, &cb_xsink), &cb_xsink);

    if (cb_xsink) {
        xsink->assimilate(cb_xsink);
        // an observer exception is fail-closed at an admission point and inert everywhere else: an
        // outcome that has already happened can never be changed by the observer
        return ev.isAdmission() ? -1 : 0;
    }

    if (!ev.isAdmission() || rv->getType() != NT_HASH) {
        return 0;
    }

    const QoreHashNode* dh = rv->get<const QoreHashNode>();
    bool exists = false;
    QoreValue av = dh->getKeyValueExistence("admit", exists);
    if (!exists || av.isNothing() || av.getAsBool()) {
        return 0;
    }

    QoreStringNodeValueHelper err(dh->getKeyValue("err"));
    QoreStringNodeValueHelper desc(dh->getKeyValue("desc"));

    xsink->raiseException(err->empty() ? SQL_MUTATION_REJECTED_ERR : err->c_str(), "%s",
        desc->empty()
            ? "the operation was rejected by the datasource mutation observer and was not executed"
            : desc->c_str());
    return -1;
}

void SqlMutationContext::endDispatch(int tid) {
    AutoLocker al(m);
    tmap_t::iterator i = tmap.find(tid);
    assert(i != tmap.end());
    assert(i->second.depth > 0);
    --i->second.depth;
    pruneThreadIntern(i);
}
