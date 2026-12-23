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

#include <set>
#include <map>

typedef std::set<AbstractThreadResource*> trset_t;

struct ArgPgm {
    QoreValue arg{};
    QoreProgram* pgm;

    DLLLOCAL ArgPgm(const QoreValue arg, QoreProgram* pgm) : arg(arg.refSelf()), pgm(pgm) {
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

    DLLLOCAL void set(AbstractThreadResource* atr);
    DLLLOCAL void set(const ResolvedCallReferenceNode* rcr, const QoreValue arg);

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

    //! Returns true if the list holds a resource of \a pgm, apart from those that a running purge has taken
    DLLLOCAL bool hasResources(const QoreProgram* pgm) const;

    //! Returns true while a purge of the list runs: the list cannot be deleted then
    DLLLOCAL bool isPurging() const {
        return snapshot;
    }
};

#endif
