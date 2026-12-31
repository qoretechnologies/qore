/*
    ThreadResourceList.cpp

    POSIX thread library for Qore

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
#include "qore/intern/ThreadResourceList.h"
#include "qore/intern/qore_thread_intern.h"
#include <qore/AbstractThreadResource.h>

ThreadResourceList::PurgeSnapshot* ThreadResourceList::findSnapshot(AbstractThreadResource* atr) const {
    for (PurgeSnapshot* s = snapshot; s; s = s->prev) {
        if (s->trset.find(atr) != s->trset.end()) {
            return s;
        }
    }
    return nullptr;
}

ThreadResourceList::PurgeSnapshot* ThreadResourceList::findSnapshot(const ResolvedCallReferenceNode* rcr) const {
    for (PurgeSnapshot* s = snapshot; s; s = s->prev) {
        if (s->crmap.find(const_cast<ResolvedCallReferenceNode*>(rcr)) != s->crmap.end()) {
            return s;
        }
    }
    return nullptr;
}

void ThreadResourceList::set(AbstractThreadResource* atr, const QoreThreadResourceOwner& owner) {
    //printd(5, "TRL::set() this: %p atr: %p\n", this, atr);
    // ignore object if already set, also if a running purge has taken it and not cleaned it up yet
    if (trset.find(atr) != trset.end() || findSnapshot(atr)) {
        return;
    }

    atr->ref();
    trset.emplace(atr, owner);
}

void ThreadResourceList::set(const ResolvedCallReferenceNode* rcr, const QoreValue arg,
        const QoreThreadResourceOwner& owner) {
    //printd(5, "TRL::set() this: %p rcr: %p\n", this, rcr);
    // ignore object if already set, also if a running purge has taken it and not cleaned it up yet
    crmap_t::iterator i = crmap.lower_bound(const_cast<ResolvedCallReferenceNode*>(rcr));
    if ((i != crmap.end() && i->first == rcr) || findSnapshot(rcr)) {
        return;
    }

    QoreProgram* pgm = rcr->getProgram();
    if (!pgm)
        pgm = getProgram();

    crmap.insert(i, crmap_t::value_type(rcr->refRefSelf(), ArgPgm(arg, pgm, owner)));
}

bool ThreadResourceList::check(AbstractThreadResource* atr) const {
    //printd(5, "TRL::check(atr: %p)\n", atr);
    return trset.find(atr) != trset.end() || findSnapshot(atr);
}

bool ThreadResourceList::check(const ResolvedCallReferenceNode* rcr) const {
    return crmap.find(const_cast<ResolvedCallReferenceNode*>(rcr)) != crmap.end() || findSnapshot(rcr);
}

bool ThreadResourceList::purge(ExceptionSink* xsink) {
    return purge(nullptr, xsink);
}

namespace {
//! Takes the resources of \a pgm (all if nullptr) out of a set and a map into those of a snapshot; allocates nothing
void take_resources(const QoreProgram* pgm, trset_t& from_ts, crmap_t& from_cm, trset_t& ts, crmap_t& cm) {
    for (trset_t::iterator i = from_ts.begin(), e = from_ts.end(); i != e;) {
        trset_t::iterator j = i++;
        if (!pgm || j->first->getProgram() == pgm) {
            ts.insert(from_ts.extract(j));
        }
    }
    for (crmap_t::iterator i = from_cm.begin(), e = from_cm.end(); i != e;) {
        crmap_t::iterator j = i++;
        if (!pgm || j->second.pgm == pgm) {
            cm.insert(from_cm.extract(j));
        }
    }
}
}

bool ThreadResourceList::purge(const QoreProgram* pgm, ExceptionSink* xsink) {
    // the resources that the list has now are taken out of it, also those of the purges that run this one and have
    // not cleaned them up yet; the resources that their cleanup sets stay in the list: the caller purges again
    PurgeSnapshot snap;
    snap.prev = snapshot;
    take_resources(pgm, trset, crmap, snap.trset, snap.crmap);
    for (PurgeSnapshot* s = snapshot; s; s = s->prev) {
        take_resources(pgm, s->trset, s->crmap, snap.trset, snap.crmap);
    }
    if (snap.trset.empty() && snap.crmap.empty()) {
        return false;
    }

    // the resources that are not cleaned up (a C++ exception) return to the list
    struct SnapshotHelper {
        ThreadResourceList* l;
        PurgeSnapshot& snap;

        SnapshotHelper(ThreadResourceList* l, PurgeSnapshot& snap) : l(l), snap(snap) {
            l->snapshot = &snap;
        }

        ~SnapshotHelper() {
            assert(l->snapshot == &snap);
            l->snapshot = snap.prev;
            while (!snap.trset.empty()) {
                auto r = l->trset.insert(snap.trset.extract(snap.trset.begin()));
                // set() does not set a resource that the snapshot has
                assert(r.inserted);
                if (!r.inserted) {
                    r.node.key()->deref();
                }
            }
            while (!snap.crmap.empty()) {
                auto r = l->crmap.insert(snap.crmap.extract(snap.crmap.begin()));
                assert(r.inserted);
                if (!r.inserted) {
                    ExceptionSink xsink2;
                    r.node.key()->deref(&xsink2);
                    r.node.mapped().arg.discard(&xsink2);
                    xsink2.clear();
                }
            }
        }
    } snapshot_helper(this, snap);

    while (!snap.trset.empty()) {
        trset_t::iterator i = snap.trset.begin();
        AbstractThreadResource* atr = i->first;
        QoreThreadResourceOwner owner = i->second;
        //printd(5, "TRL::purge() this: %p cleaning up atr: %p\n", this, atr);
        // we have to remove the thread resource from the list before running cleanup in case of user thread resources
        // where the cleanup routine will cause the object to be deleted and therefore for remove_thread_resource() to
        // be called which can result in a crash
        snap.trset.erase(i);

        // every cleanup runs with a clean xsink: with an exception of another resource in it, the code would not run
        ExceptionSink xsink2;
        // this reference can be the last one: a resource whose owning object was destroyed
        // while this thread still held it outlives that object, and then only the purge can
        // free it.  A resource that has to release something when it is freed - a datasource
        // has to close its connection - can only do that with an ExceptionSink to report
        // errors to, so the resource is dereferenced with the one of its cleanup.  The
        // parameterless deref() has nowhere to report anything, which is why
        // ManagedDatasource::deref() asserts there that it is never the last reference: that
        // holds for remove() below, where the caller owns a reference, and not here.
        {
            // the resources of a Program are purged when it is deleted, also by a deletion loop, which stays in place
            // at the stack limit for the release of the resource
            RObject::DestructorCodeHelper data_helper(true);
            QoreThreadResourceCleanupScope owner_scope(owner);
            ReferenceHolder<QoreProgram> routine_pgm(&xsink2);
            ProgramThreadCountContextHelper ctx;
            QoreThreadResourceRoutine routine(owner_scope, owner, routine_pgm, ctx, &xsink2, xsink);
            ReferenceHolder<AbstractThreadResource> holder(atr, &xsink2);
            {
                // the cleanup can call code, also at the stack limit, on the part of the stack kept for destructors
                RObject::DestructorCodeHelper code_helper;
                atr->cleanup(&xsink2);
            }
        }
        if (xsink2) {
            xsink->assimilate(xsink2);
        }
    }

    while (!snap.crmap.empty()) {
        crmap_t::iterator i = snap.crmap.begin();
        ResolvedCallReferenceNode* rcr = i->first;
        QoreValue arg = i->second.arg;
        QoreThreadResourceOwner owner = i->second.owner;
        //printd(5, "TRL::purge() this: %p cleaning up rcr: %p\n", this, rcr);
        // we have to remove the thread resource from the list before running cleanup
        snap.crmap.erase(i);

        // issue #3571: make sure that every time we run the callback, we run with a clean xsink
        ExceptionSink xsink2;
        {
            // as above; the routine and its argument are released here
            RObject::DestructorCodeHelper data_helper(true);
            QoreThreadResourceCleanupScope owner_scope(owner);
            ReferenceHolder<QoreProgram> routine_pgm(&xsink2);
            ProgramThreadCountContextHelper ctx;
            QoreThreadResourceRoutine routine(owner_scope, owner, routine_pgm, ctx, &xsink2, xsink);
            // also the argument is released in the routine's context, but for the stack limit, where a deletion loop
            // deletes it later: its destructors run in calls of their own
            ReferenceHolder<ResolvedCallReferenceNode> holder(rcr, &xsink2);
            ValueHolder arg_holder(arg, &xsink2);
            ReferenceHolder<QoreListNode> args(&xsink2);
            if (arg) {
                args = new QoreListNode(autoTypeInfo);
                args->push(arg_holder.release(), &xsink2);
            }
            {
                RObject::DestructorCodeHelper code_helper;
                rcr->invoke(*args, &xsink2).discard(&xsink2);
            }
        }
        if (xsink2) {
            xsink->assimilate(xsink2);
        }
    }

    //printd(5, "TRL::purge() this: %p pgm: %p done\n", this, pgm);
    return true;
}

int ThreadResourceList::remove(AbstractThreadResource* atr) {
    //printd(5, "TRL::remove() this: %p atr: %p\n", this, atr);

    trset_t* s = &trset;
    trset_t::iterator i = s->find(atr);
    if (i == s->end()) {
        // a resource that a running purge has taken and not cleaned up yet
        PurgeSnapshot* snap = findSnapshot(atr);
        if (!snap) {
            return -1;
        }
        s = &snap->trset;
        i = s->find(atr);
    }

    // the resource leaves the list before it is dereferenced: its release can change the list
    s->erase(i);
    atr->deref();
    return 0;
}

int ThreadResourceList::remove(const ResolvedCallReferenceNode* rcr, ExceptionSink* xsink) {
    //printd(5, "TRL::remove() this: %p rcr: %p\n", this, rcr);

    crmap_t* m = &crmap;
    crmap_t::iterator i = m->find(const_cast<ResolvedCallReferenceNode*>(rcr));
    if (i == m->end()) {
        // a resource that a running purge has taken and not cleaned up yet
        PurgeSnapshot* snap = findSnapshot(rcr);
        if (!snap) {
            return -1;
        }
        m = &snap->crmap;
        i = m->find(const_cast<ResolvedCallReferenceNode*>(rcr));
    }

    // the resource leaves the list before it is dereferenced: the release of the call reference or of its argument
    // can run code that changes the list
    ResolvedCallReferenceNode* r = i->first;
    QoreValue arg = i->second.arg;
    m->erase(i);
    r->deref(xsink);
    arg.discard(xsink);
    return 0;
}
