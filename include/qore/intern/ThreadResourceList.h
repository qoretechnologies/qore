/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ThreadResourceList.h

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

#ifndef _QORE_THREADRESOURCELIST_H

#define _QORE_THREADRESOURCELIST_H

#include <cstdint>
#include <set>
#include <map>

class ProgramThreadCountContextHelper;
class ThreadData;

//! The owner that the resources set by the cleanup routine of a resource are counted for (see QoreReleaseBound)
/** Determined when the resource is set, as the cleanup can be run by a cleanup function that other code calls
*/
struct QoreThreadResourceOwner {
    //! the key of the owner if it has a count for a manager, or 0; made of a unique ID, so that it stays valid
    uint64_t key = 0;
    //! the ID of the Program of the resource, or for a resource of no Program that of the code that set it, or 0
    qore_program_id_t pgm_id = 0;
    //! false for a resource that is set without an owner: its cleanup is counted for the code that runs it
    bool known = false;
    //! the ID of the Program that the cleanup() method of an object runs in, if it is another one than pgm_id, or 0
    qore_program_id_t cleanup_pgm_id = 0;
};

//! Counts what a cleanup routine sets for the owner of its resource while the routine runs (see QoreReleaseBound)
/** The calls that the thread makes from the scope on are searched for an owner.  Until the routine is started and after
    it has ended (see QoreThreadResourceRoutine), the thread's current Program is the one that runs the cleanup, which
    is no owner: the code that runs then is that of the entry into the Program of the resource and of its end
*/
class QoreThreadResourceCleanupScope {
public:
    DLLLOCAL QoreThreadResourceCleanupScope(const QoreThreadResourceOwner& owner);
    DLLLOCAL ~QoreThreadResourceCleanupScope();

    DLLLOCAL QoreThreadResourceCleanupScope(const QoreThreadResourceCleanupScope&) = delete;
    DLLLOCAL QoreThreadResourceCleanupScope& operator=(const QoreThreadResourceCleanupScope&) = delete;

    //! Returns the key of the owner, or 0
    DLLLOCAL uint64_t getKey() const {
        return key;
    }

    //! Returns true while the routine runs
    DLLLOCAL bool isStarted() const {
        return started;
    }

    //! Returns the context of the thread that the search ends at, or nullptr
    /** The one in which the routine was started, while it runs, otherwise the one of the code that runs the cleanup
    */
    DLLLOCAL const ProgramThreadCountContextHelper* getStart() const {
        return start;
    }

    //! Returns true once for each Program of the resource, for the first entry of the thread into it
    /** An object can have two: that of the object, and that of the class that has its cleanup() method, which runs
        there; the method can be inherited from a class of another Program, such as that of a module.

        See qore_release_first_entry_refused()

        @param id the ID of the Program entered
        @param ctx the context of the code that enters it: true is returned only for an entry that the cleanup makes
        itself, not for one made by code that it has entered
    */
    DLLLOCAL bool takeFirstEntry(qore_program_id_t id, const ProgramThreadCountContextHelper* ctx) {
        assert(id);
        if (ctx != start) {
            return false;
        }
        if (id == pgm_id) {
            pgm_id = 0;
            return true;
        }
        if (id == cleanup_pgm_id) {
            cleanup_pgm_id = 0;
            return true;
        }
        return false;
    }

private:
    friend class QoreThreadResourceRoutine;

    //! nullptr if the resource has no known owner: the scope does nothing
    ThreadData* td = nullptr;
    uint64_t key;
    //! see QoreThreadResourceOwner::pgm_id; 0 once the entry has been taken (see takeFirstEntry())
    qore_program_id_t pgm_id;
    //! see QoreThreadResourceOwner::cleanup_pgm_id; 0 once the entry has been taken
    qore_program_id_t cleanup_pgm_id;
    //! see getStart()
    const ProgramThreadCountContextHelper* start = nullptr;
    //! the context of the code that runs the cleanup, or nullptr
    const ProgramThreadCountContextHelper* outer = nullptr;
    QoreThreadResourceCleanupScope* prev = nullptr;
    bool started = false;
};

//! Starts the cleanup routine of a resource in the Program of the resource (see QoreThreadResourceCleanupScope)
/** Code that runs in the thread's current Program enters no context, so its calls would look like calls of the routine
    if the current Program were that of the code that runs the cleanup.  If a sandbox governs that Program, the Program
    of the resource is therefore entered first: every other Program whose code runs then has a context of its own,
    also the one that runs the cleanup.  Nothing is entered in any other case.

    If the thread initialization code of the Program entered fails, its exception is reported and the routine runs,
    while a call of the routine that enters the Program itself does not run it then.  This is intended: a resource that
    exists is cleaned up, and the exception is not lost.
*/
class QoreThreadResourceRoutine {
public:
    /** @param scope the scope of the resource's owner
        @param owner the owner
        @param pgm takes the reference to the Program entered; released after \a ctx
        @param ctx a context that is not used yet; left after this object is destroyed
        @param xsink the exception sink of the cleanup, which must be empty
        @param report takes the exceptions of the entry and thread initialization code of a Program that was entered
    */
    DLLLOCAL QoreThreadResourceRoutine(QoreThreadResourceCleanupScope& scope, const QoreThreadResourceOwner& owner,
            ReferenceHolder<QoreProgram>& pgm, ProgramThreadCountContextHelper& ctx, ExceptionSink* xsink,
            ExceptionSink* report);

    DLLLOCAL ~QoreThreadResourceRoutine() {
        scope.started = false;
        scope.start = scope.outer;
    }

    DLLLOCAL QoreThreadResourceRoutine(const QoreThreadResourceRoutine&) = delete;
    DLLLOCAL QoreThreadResourceRoutine& operator=(const QoreThreadResourceRoutine&) = delete;

private:
    QoreThreadResourceCleanupScope& scope;
};

typedef std::map<AbstractThreadResource*, QoreThreadResourceOwner> trset_t;

struct ArgPgm {
    QoreValue arg{};
    QoreProgram* pgm;
    QoreThreadResourceOwner owner;

    DLLLOCAL ArgPgm(const QoreValue arg, QoreProgram* pgm, const QoreThreadResourceOwner& owner)
            : arg(arg.refSelf()), pgm(pgm), owner(owner) {
    }
};

typedef std::map<ResolvedCallReferenceNode*, ArgPgm> crmap_t;

class ThreadResourceList {
private:
    trset_t trset;
    crmap_t crmap;

    //! The resources that a purge has taken out of the list and not cleaned up yet
    /** A purge releases the resources that the list had when it started; those that their cleanup sets meanwhile stay
        in the list for the next purge.  The resources taken out are still the list's: set(), check() and remove() find
        them.  A purge that the cleanup runs (a Program deleted in a cleanup routine, for example) has a snapshot of
        its own, linked to that of the purge that runs it, and takes the resources that it purges out of that one too.
    */
    struct PurgeSnapshot {
        trset_t trset;
        crmap_t crmap;
        PurgeSnapshot* prev;
    };

    //! the snapshot of the innermost purge that runs, or nullptr
    PurgeSnapshot* snapshot = nullptr;

    //! Returns the snapshot that holds \a atr, or nullptr
    DLLLOCAL PurgeSnapshot* findSnapshot(AbstractThreadResource* atr) const;
    //! Returns the snapshot that holds \a rcr, or nullptr
    DLLLOCAL PurgeSnapshot* findSnapshot(const ResolvedCallReferenceNode* rcr) const;

public:
    ThreadResourceList* prev;

    DLLLOCAL ThreadResourceList(ThreadResourceList* p = nullptr) : prev(p) {
    }

    DLLLOCAL ~ThreadResourceList() {
        assert(trset.empty());
        assert(crmap.empty());
        assert(!snapshot);
    }

    DLLLOCAL void set(AbstractThreadResource* atr, const QoreThreadResourceOwner& owner = {});
    DLLLOCAL void set(const ResolvedCallReferenceNode* rcr, const QoreValue arg, const QoreThreadResourceOwner& owner);

    DLLLOCAL bool check(AbstractThreadResource* atr) const;
    DLLLOCAL bool check(const ResolvedCallReferenceNode* rcr) const;

    // returns 0 if removed, -1 if not found
    DLLLOCAL int remove(AbstractThreadResource* atr);
    // returns 0 if removed, -1 if not found
    DLLLOCAL int remove(const ResolvedCallReferenceNode* rcr, ExceptionSink* xsink);

    //! Purges all the resources of the list; see below
    DLLLOCAL bool purge(ExceptionSink* xsink);

    //! Purges the resources of the list, or those of \a pgm (a Program that is deleted)
    /** Cleans up the resources that the list holds when it is called, including those that the purges that run it have
        not cleaned up yet; those that their cleanup sets stay in the list (see PurgeSnapshot), so that the caller must
        purge until there is nothing left.

        @return true if there was a resource to clean up, false if not (no code was run then)
    */
    DLLLOCAL bool purge(const QoreProgram* pgm, ExceptionSink* xsink);

    //! Returns true if the list holds no resource of either kind, apart from those that a running purge has taken
    DLLLOCAL bool empty() const {
        return trset.empty() && crmap.empty();
    }

    //! Returns true while a purge of the list runs: the list cannot be deleted then
    DLLLOCAL bool isPurging() const {
        return snapshot;
    }
};

#endif
