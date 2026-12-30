/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePendingClassIntern.h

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

#ifndef _QORE_INTERN_QOREPENDINGCLASSINTERN_H
#define _QORE_INTERN_QOREPENDINGCLASSINTERN_H

// The library side of the pending class types of include/qore/QorePendingClass.h (qore#7703)
//
// The types of a pending class are the types of an internal placeholder class (a builtin class with the name and the
// path of the class, no methods and no members, in no namespace), whose class specs (QTS_CLASS) name the placeholder
// until the pending class is bound; binding stores the class in them (QoreTypeSpec::bindPendingClass()), so that
// they are the plain class specs of that class from then on, and every code path that checks, matches or compares a
// class type handles them as it does any class type, at no cost to the other types.  A compound type that copies the
// specs of its members (a union, a wildcard type with a bound) registers its copies of a placeholder's specs
// (qore_pending_class_track_copied_specs()), which are bound with it.  The placeholder of a Program-scoped pending
// class is a mortal declaration (program_local) that the Program holds until it has released its declarations and
// code, and that the declaration lifetime system retires and frees as a declaration of the Program.  See
// design/pending-class-type.md.

#include <qore/common.h>

#include <set>
#include <vector>

class QoreClass;
class QoreTypeInfo;
class QoreTypeOwner;
class QoreThreadLock;
class qore_class_private;
class qore_program_private;

//! Registers the class specs of \a ti (a union or a wildcard type just made, before it is published) that are copies
//! of the specs of an unbound pending class's types, so that they are bound with it, and records \a ti as naming
//! the class bound to a Program-scoped pending class whose specs it copied (qore#7703)
/** Called with the complex types lock held; takes the lock of the registry of the pending classes
    (QFLR_PENDING_CLASSES) only if \a ti has such a spec

    @throw std::bad_alloc if the registration cannot allocate its memory; nothing is registered then
*/
DLLLOCAL void qore_pending_class_track_copied_specs(const QoreTypeInfo* ti);

//! Adds the types of the Program-scoped pending classes bound to the class \a retiring, and the compound types that
//! copied their specs, to \a named, so that the retirement of the class orphans their pointers to it, and forgets the
//! class (qore#7703)
/** Called by qore_purge_and_orphan_derived_types() with the complex types lock held; takes the lock of the registry
    of the pending classes.  Takes a reference to the placeholder class of each pending class found (added to \a held),
    which the caller releases with qore_pending_class_release_held() once the types are orphaned, so that the
    placeholder and its types are not freed meanwhile; a placeholder class that qore_type_retirement_free() is freeing
    (its count is zero and type_owner_freeing is set) is skipped, as its types are freed with it, and one whose last
    reference was released while it is being retired is referenced as any other
*/
DLLLOCAL void qore_pending_class_collect_named_locked(QoreTypeOwner* retiring, std::set<const QoreTypeInfo*>& named,
        std::vector<const QoreClass*>& held);

//! Releases the references that qore_pending_class_collect_named_locked() took to the placeholder classes, once their
//! types are orphaned; called without the type locks
DLLLOCAL void qore_pending_class_release_held(const std::vector<const QoreClass*>& held);

//! Removes the copies made by the compound types given (derived types retired, or a union that could not be
//! published) from the pending classes (qore#7703); called without the registry's lock
DLLLOCAL void qore_pending_class_untrack_copied_types(const std::vector<QoreTypeInfo*>& types);

//! Removes the copies made by the compound type \a ti, which was made and could not be published, from the pending
//! classes; allocates nothing; called without the registry's lock (qore#7703, issue #6419)
DLLLOCAL void qore_pending_class_untrack_copied_type(const QoreTypeInfo* ti) noexcept;

//! Returns the path of the class of an unbound pending class that \a ti names, directly, as a union member or as
//! the element type of a container type (to the depth of a few levels), or nullptr (qore#7703)
/** For the description of a type error, which ends with <tt>class '<path>' is not available yet</tt>
*/
DLLLOCAL const char* qore_type_unbound_pending_class_path(const QoreTypeInfo* ti);

//! Called by the destructor of a placeholder class before its types are freed (qore#7703)
DLLLOCAL void qore_pending_placeholder_destroyed(const qore_class_private* p);

//! Releases the references of a Program to the pending classes scoped to it, once it has released its declarations
//! and code, and refuses new ones (qore#7703)
DLLLOCAL void qore_program_release_pending_classes(qore_program_private* pp);

//! Frees the global pending classes and their placeholder classes at library cleanup (delete_qore_types())
DLLLOCAL void qore_free_pending_classes();

//! Returns the number of placeholder classes that are not freed, of Program-scoped pending classes, and of the
//! placeholder classes that the retirements of the classes bound collected and skipped (qore#7703)
DLLLOCAL void qore_dbg_pending_class_counts(int64& placeholders, int64& scoped, int64& collected, int64& skipped,
        int64& copies);

#ifdef DEBUG
//! The points at which a test can hold the thread that releases a placeholder class (debug builds only)
enum QoreDbgPendingHoldPoint : int {
    //! in qore_pending_placeholder_destroyed(), called by qore_type_retirement_free() through the destructor of its
    //! private data: its class object is freed, and its entry is still in the registry
    QORE_DBG_PENDING_HOLD_FREE = 0,
    //! in qore_type_owner_release_last(): its last reference is released and it is marked retired, before the
    //! retirement takes its own reference (qore_dbg_pending_placeholder_retiring())
    QORE_DBG_PENDING_HOLD_RETIRING = 1,
    //! in the retirement of a declaration that a pending class is bound to: the retired derived types that name it
    //! (with the copies of the pending classes' types) are collected and not orphaned yet; the thread is quiescent
    //! while it is held, as a thread outside Qore code is (issue #6419).  A wait frees retired types that no thread
    //! reads when it ends, so no wait starts if the point is not armed (issue #9864)
    QORE_DBG_PENDING_HOLD_ORPHANING = 2,
};

//! Arms a hold at the point: the next thread that reaches it for a placeholder class waits there until
//! qore_dbg_pending_placeholder_release() (for the tests)
DLLLOCAL void qore_dbg_pending_placeholder_hold_arm(int point);
//! Waits until a thread is held at the point, or its hold is released without one; returns true if one is held
DLLLOCAL bool qore_dbg_pending_placeholder_wait_held(int point);
//! Waits until a thread waits in qore_dbg_pending_placeholder_wait_held() for the point, at most \a timeout_ms
//! milliseconds; returns true if one does (issue #6419)
DLLLOCAL bool qore_dbg_pending_placeholder_wait_waiter(int point, int timeout_ms);
//! Releases the thread held at the point, if any, and disarms its hold
DLLLOCAL void qore_dbg_pending_placeholder_release(int point);
//! The retiring point (QORE_DBG_PENDING_HOLD_RETIRING) for the declaration \a owner: holds the calling thread if
//! the point is armed and \a owner is the placeholder class of a pending class
DLLLOCAL void qore_dbg_pending_placeholder_retiring(const QoreTypeOwner* owner);
//! The orphaning point (QORE_DBG_PENDING_HOLD_ORPHANING): holds the calling thread, quiescent, if the point is armed
DLLLOCAL void qore_dbg_pending_orphaning_hold();
#endif

// defined in lib/QoreTypeInfo.cpp
//! Returns the lock of the complex (derived) types
DLLLOCAL QoreThreadLock& qore_complex_type_lock();
//! Records \a key as a key of a derived type: its declaration is retired, not freed, when its last reference is
//! released; the caller holds the complex types lock
DLLLOCAL void qore_type_note_derived_key_locked(const void* key);
//! Records that \a ti names the declaration \a owner: its pointers to it are orphaned when it is retired; the caller
//! holds the complex types lock
DLLLOCAL void qore_type_note_named_locked(QoreTypeOwner* owner, const QoreTypeInfo* ti);
//! Removes the records of qore_type_note_named_locked() for the types given; takes the complex types lock
DLLLOCAL void qore_type_unnote_named(const QoreTypeInfo* t1, const QoreTypeInfo* t2);
//! As qore_type_unnote_named(); the caller holds the complex types lock
DLLLOCAL void qore_type_unnote_named_locked(const QoreTypeInfo* t1, const QoreTypeInfo* t2);

#endif
