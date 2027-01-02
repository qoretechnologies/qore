/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreObjectIntern.h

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

#ifndef _QORE_QOREOBJECTINTERN_H

#define _QORE_QOREOBJECTINTERN_H

#include "qore/intern/VRMutex.h"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <vector>

// Qore DCG / cycle check defines are in QoreLibIntern.h

#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreException.h"
#include "qore/intern/RSection.h"
#include "qore/intern/RSet.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreMiscMembersOps.h"

class QoreReferenceBindPairList;

#define OS_OK            0
#define OS_DELETED      -1
//! the status of an object that the thread with TID 0 destroys
/** q_gettid() is 0 in the signal handler thread (get_signal_thread_entry()) and in code that runs once its thread's
    data is destroyed, which is OS_OK: such a deletion marks the object with this value instead, so that it is seen
    being destroyed (qore_object_private::getDestroyingStatus())
*/
#define OS_DESTROYING_TID0 -2

// object access constants
#define QOA_OK           0
#define QOA_PRIV_ERROR   1
#define QOA_PUB_ERROR    2

class LValueHelper;

// ---- objects that a process-wide registration accepted (qore#7882) ----
//! The kind of a member write of a registered object, for qore_object_private::checkRegisteredChange(): checked as
//! QRCK_DATA for governed code; the objects that host code stores are marked as registered (internal only)
#define QRCK_MEMBER_DATA 2
//! Returns the decision of the registered-object rule for the calling code: 0 for code that no sandbox governs, 1
//! for trusted (governed) code, whose changes are value-checked, -1 for code that changes no registered object
//! (restricted code or code that acts for it, code under an isolation domain but for the host code of a policy barrier
//! that it called, see qore_sandbox_policy_elevated(); fails closed)
DLLLOCAL int qore_registered_caller_decision();
//! Checks whether trusted (governed) code may store \a count values in a registered object: plain data, or registered
//! objects that pass the registration check's tests of the object itself (\a attach: each value must be such an
//! object); one check for all the values, which visits each list and hash once and bounds the values together
//! (QoreRegisteredValueCheck::MaxValues); with \a xsink, the limits of the calling code's sandbox and the
//! cancellation of the thread are checked every 4096 values (qore#7882)
/** @return 0 if the values pass, -1 if not (\a desc says why), -2 if a limit or a cancellation stopped the check (its
    exception was raised in \a xsink)
*/
DLLLOCAL int qore_registered_values_check(const QoreValue* values, size_t count, bool attach, std::string* desc,
        ExceptionSink* xsink);
//! Checks whether the arguments of a method hold no object, code or reference, also in their lists and hashes: plain
//! data only, also not a registered object; otherwise as qore_registered_values_check() (qore#9790)
/** @return 0 if the arguments are plain data, -1 if not or if they exceed a limit of the check (\a desc says why), -2
    if a limit or a cancellation stopped the check (its exception was raised in \a xsink)
*/
DLLLOCAL int qore_plain_args_check(const QoreListNode* args, std::string* desc, ExceptionSink* xsink);
//! Checks whether trusted (governed) code may replace the \a old_values of \a count members of a registered object
//! with \a new_values (a member write, or a merge): qore_registered_values_check() for the new values, and no object
//! or code that the old value of a member held strongly is dropped by the new value of the same member, unless that
//! new value is itself a registered object (an attach-class change); the collections share one bound and the limit
//! checks; returns as qore_registered_values_check() (qore#7882)
DLLLOCAL int qore_registered_changes_check(const QoreValue* old_values, const QoreValue* new_values, size_t count,
        std::string* desc, ExceptionSink* xsink);
struct QoreWeakTargetHolder;
//! Checks whether code that does not own a lent object may replace the \a old_values of \a count public members with
//! \a new_values: a new value holds no code, no reference and no object, also not in its lists and hashes and not by a
//! weak reference, that the old value of the same member did not hold; the limits of the walk, which refuse the change
//! too, and the results are those of qore_registered_changes_check(); a list or a hash that a weak reference designates
//! is read in a copy, as other code can change it meanwhile: \a held gets the copies, which the caller releases with no
//! lock held (qore#9701)
DLLLOCAL int qore_lent_changes_check(const QoreValue* old_values, const QoreValue* new_values, size_t count,
        QoreWeakTargetHolder& held, std::string* desc, ExceptionSink* xsink);
struct QoreRegisteredObjectList;
class qore_object_private;

//! Checks and marks the values that a builtin method stores in the private data of \a self, an object that a
//! process-wide registration can have accepted; the one rule of every such setter (qore#6948)
/** Called first, before the method changes anything.  If \a self is not registered, it returns 0 at the cost of one
    atomic load.  Otherwise:
    - the change is checked with qore_check_registered_object_change() (\a kind): code that a sandbox governs stores
      only plain data or objects that are registered too, and no code
    - each value is then marked with qore_registered_object_mark_store(): code that no sandbox governs has the whole
      graph of what it stores marked as registered, which refuses an object of a class that sandboxed code declared
      and code of a sandboxed Program, as a store in a member of a registered object does

    @param self the object whose private data the method changes; nullptr: nothing is checked
    @param kind \c QRCK_DATA for data (a value, a result, an option), \c QRCK_ATTACH for what the object uses (a
    callback, a queue, a certificate, a child object), also its removal (\a count 0)
    @param values the values stored, or nullptr if \a count is 0
    @param count the number of values
    @param what what the caller tried to do, phrased for an object (ex: \c "set the event queue of")
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the change is refused
    @param submit true for a submission of work to \a self (a task of a thread pool): the change is checked as
    qore_check_registered_object_submit() checks it (qore#8245)

    @return 0 if the method may store the values, -1 if an exception was raised
*/
DLLLOCAL int qore_registered_object_store(const QoreObject* self, QoreRegisteredChangeKind kind,
        const QoreValue* values, size_t count, const char* what, ExceptionSink* xsink, bool submit = false);

//! Checks and marks the arguments of a builtin method that stores them in the private data of \a self (qore#6948)
/** As qore_registered_object_store(), with each argument checked as what it is: an object, a call reference or a
    closure as what the object uses (\c QRCK_ATTACH), any other value as data (\c QRCK_DATA); a call with no
    arguments, or with only arguments that hold no value or an immediate value (an int, a float or a bool), removes
    what the object uses (\c QRCK_ATTACH with no values), which code that a sandbox governs cannot do
*/
DLLLOCAL int qore_registered_object_store_args(const QoreObject* self, const QoreListNode* args, const char* what,
        ExceptionSink* xsink, bool submit = false);

//! The rule of every builtin method that stores values in the private data of an object that a process-wide
//! registration can accept (qore#6948)
/** A method checks the values that it stores only if the object is registered, and a registration marks an object
    before it reads its private data (with the values visitor of the class), so a registration that marked the object
    between the check and the store would not have seen the object as registered when the values were checked.  The
    object is therefore pinned from the check to the end of the store (end(), or the destructor) when it was not
    registered when the method started, and the pin tells every walk that marks the object what the store adds
    (qore_registered_store_mark()).  The mark (there), and the test of the mark and the record of what the store adds
    (here) are made under the lock of the entry of the pin table of the object, so either:
    - the store sees the mark, and checks its values as for a registered object before it stores them (a refusal
      stores nothing), or
    - the store recorded its values on the pin first, and the walk that marks the object reads them as contents of
      the object, as if they had been stored before the registration (the values that a store records and does not
      store, as it fails after its check, are marked too: that fails closed), or
    - the store attaches code by name (QoreRegisteredAttach), which no walk reads: whether code that a sandbox governs
      makes it is recorded when the pin is made, and a walk that finds the pin of such a change refuses the object,
      as it would have once the change had ended (endAttach()).

    No walk waits for a store (qore#9569): a walk that waited could wait for a store that waits for a lock that the
    walking thread holds (a Qore Mutex that the constant initializer of a parse takes, ex).  A walk that finds a pin of
    its own thread (code that the store runs) fails closed (\c QRMR_STORE_PENDING).  A store is never refused after it
    was made.

    Lock order: the lock of an entry of the pin table is taken last: with it held, a thread takes no other lock but
    for a try-lock of the object that is marked (qore_object_private::markRegisteredIfNothingToRead()), the lock of
    the rules for the private data of builtin classes (private_data_needs_read(), shared) and the lock of the
    governed-attach marks (qore_object_mark_governed_attach()), under neither of which another lock is taken, and runs
    no Qore code.  A QoreRegisteredStore is a stack object of the thread that made it, which releases its pin; it never
    moves to another thread.  Usage:
    @code{.cpp}
QoreRegisteredStore rs(self);
if (rs.check(args, "set the event queue of", xsink)) {
    return QoreValue();
}
// store the values
rs.end();
    @endcode
*/
//! Marks \a obj for a registration: \a mark is called with \a arg and the private data of \a obj under the lock of the
//! entry of the pin table of \a obj, which a store takes to test the mark and to record its values (qore#6948,
//! qore#9569; see QoreRegisteredStore)
/** Every walk that marks an object (the marking walk, and the marks of a governed registration) marks it here, so
    that every value that a store of a builtin method stores in it is either checked by the store (it sees the mark)
    or read by the walk (\a recorded).  No walk waits for a store.

    @param obj the object to mark
    @param refuse_governed_attach true to leave \a obj unmarked and return -4 if code that a sandbox governs attached
    code to it by name (an import, a load, a parse) when it was not registered, or is making such a change now (or a
    removal: it fails closed), which no registration accepts (qore#9569)
    @param mark marks \a obj; it takes no lock (a try-lock of \a obj at most) and runs no Qore code
    @param arg the argument of \a mark
    @param recorded if not null, gets a reference to each value that a store of another thread that pins \a obj
    recorded (it stores them in \a obj), which the caller reads as contents of \a obj and releases; it is filled
    before \a mark is called
    @param attach_desc if not null, gets the description of the change if -4 is returned for a change that is being
    made (the description of one that ended is qore_object_governed_attach_desc())

    @return 0 if \a obj was marked, -1 if a store of the calling thread pins it (code that the store runs, which the
    walk cannot read the values of), -4 (see \a refuse_governed_attach), -5 if out of memory; \a obj is marked only if
    0 is returned; nothing is added to \a recorded otherwise
*/
DLLLOCAL int qore_registered_store_mark(const QoreObject* obj, bool refuse_governed_attach,
        void (*mark)(qore_object_private* opriv, void* arg), void* arg, std::vector<QoreValue>* recorded = nullptr,
        std::string* attach_desc = nullptr);

//! What qore_registered_store_governed_attach() tests
enum QoreGovernedAttachTest {
    //! the changes by name: not a parse or a commit, which makes the Program a sandboxed one
    QGAT_BY_NAME,
    //! as QGAT_BY_NAME; if there is none, the object is marked as a handle that a registration accepted, under the same
    //! lock (AG_REGISTERED_HANDLE): a later change by name of governed code is refused (qore#9790)
    QGAT_MARK_HANDLE,
    //! every change, also a parse or a commit: for an object that is no handle
    QGAT_ANY,
};

//! Returns true if code that a sandbox governs attaches code to \a obj by name now (a pin of the change), or did when
//! it was not registered (qore#9569)
/** Tested under the lock of the entry of \a obj, as qore_registered_store_mark() tests it, but without marking
    \a obj: for an object that a walk accepts without marking it (the opaque handle of a sandboxed Program), and for a
    check that marks nothing

    @param attach_desc if not null, gets the description of a change that is being made (the description of one that
    ended is qore_object_governed_attach_desc())
    @param test the changes that count and what is marked, see QoreGovernedAttachTest
*/
DLLLOCAL bool qore_registered_store_governed_attach(const QoreObject* obj, std::string* attach_desc = nullptr,
        QoreGovernedAttachTest test = QGAT_BY_NAME);

#ifdef DEBUG
//! Runs the code that qore_dbg_set_registered_store_hook() set once, if any, and if it was set for this point
//! (\a before_record: before the store records its values on its pin); returns -1 if it raised an exception (tests,
//! qore#6948, qore#9569)
DLLLOCAL int qore_dbg_run_registered_store_hook(ExceptionSink* xsink, bool before_record = false);
#endif

class QoreRegisteredStore {
public:
    //! the tag of the constructor of a change that attaches code or storage by name (QoreRegisteredAttach)
    enum AttachTag { Attach };

    //! Pins \a self if it is not registered (see the class description)
    DLLLOCAL QoreRegisteredStore(const QoreObject* self);

    //! Pins \a self if it is not registered, for a change that attaches code or storage by name or removes what it
    //! uses (\a what describes it): records whether code that a sandbox governs makes it (see the class description)
    DLLLOCAL QoreRegisteredStore(const QoreObject* self, AttachTag, const char* what);

    //! Releases the pin if the method returned before end(), also on an exception
    DLLLOCAL ~QoreRegisteredStore() {
        if (pinned) {
            unpin();
        }
    }

    QoreRegisteredStore(const QoreRegisteredStore&) = delete;
    QoreRegisteredStore& operator=(const QoreRegisteredStore&) = delete;

    //! Checks and marks the values before they are stored; returns -1 if an exception was raised (nothing is stored)
    DLLLOCAL int check(QoreRegisteredChangeKind kind, const QoreValue* values, size_t count, const char* what,
            ExceptionSink* xsink) {
        if (qore_registered_object_store(self, kind, values, count, what, xsink) || checked(xsink, true)) {
            return -1;
        }
        // a walk marked the object since the pin: the values are checked as for a registered object
        if (record(nullptr, values, count) && qore_registered_object_store(self, kind, values, count, what, xsink)) {
            return -1;
        }
        return checked(xsink);
    }

    //! Checks and marks the arguments before they are stored; returns -1 if an exception was raised; \a submit: a
    //! submission of work (see qore_registered_object_store())
    DLLLOCAL int check(const QoreListNode* args, const char* what, ExceptionSink* xsink, bool submit = false) {
        if (qore_registered_object_store_args(self, args, what, xsink, submit) || checked(xsink, true)) {
            return -1;
        }
        // a walk marked the object since the pin: the arguments are checked as for a registered object
        if (record(args, nullptr, 0) && qore_registered_object_store_args(self, args, what, xsink, submit)) {
            return -1;
        }
        return checked(xsink);
    }

    //! Ends the store: releases the pin (see the class description)
    DLLLOCAL void end() {
        if (pinned) {
            unpin();
        }
    }

    //! Ends a change that stores no value that a walk could judge (code or storage attached by name: an import, a
    //! load, a parse, a commit; or a removal) of an object that was not registered when the change started
    /** The walk of a registration does not read code attached by name, so the object records the change instead:
        if code that a sandbox governs made it, the object is marked as one that governed code attached code to
        (qore_object_mark_governed_attach()) before the pin is released, and no registration accepts it from then
        on; a walk that finds the pin before refuses the object too (qore#9569).  The change itself is not refused: it
        was made to an object that was not registered, as one made before any registration is, and the registration
        fails instead, so that no registered object holds code that governed code attached and code that governed
        code was told was refused never stays in an object (qore#6948).  A change of host code (code that no sandbox
        governs) records nothing.  Also a change that raised an exception (it can have been made in part) is recorded
        (fails closed).  A change that attaches nothing (\a attaches false: a removal, as of the pending code or of a
        saved object) records nothing either: it cannot put code in a registry.  Needs the constructor of a change
        (\c Attach), which made the decision.
    */
    DLLLOCAL void endAttach(const char* what, bool attaches = true);

protected:
    //! Refuses a change of governed code that attaches code by name to a Program that a registration accepted as a
    //! handle before the pin was made (qore#9790); returns -1 if an exception was raised
    /** Such a Program is not marked as registered, as its contents are its own, but what is attached to it by name
        would run for whoever reaches the Program through the registry.  A registration that accepts the Program after
        the pin was made finds the pin and is refused instead.  A parse or a commit is refused too, but for one of the
        Program's own code or of host code that acts for governed code: its text would be the Program's own code from
        then on.  Before the registration it makes the Program a sandboxed one, whose text is that of the code that a
        sandbox governs, and is no reason to refuse it.
    */
    DLLLOCAL int checkHandle(const char* what, ExceptionSink* xsink) const;

private:
    const QoreObject* self;
    bool was_registered = false;
    //! true if a registration had accepted the object as a handle when the pin was made (qore#9790)
    bool was_handle = false;
    bool pinned = false;
    //! true for a change that attaches code or storage by name (the \c Attach constructor)
    bool attach = false;
    //! true if code that a sandbox governs makes the change (\c Attach; set when the pin is made, fails closed)
    bool governed_attach = false;
    //! true if the Program of the governed code of the change is known
    bool attach_has_pgm = false;
    int pin_tid = 0;
    //! the ID of the Program of the governed code of the change
    qore_program_id_t attach_pgm_id = 0;
    //! the description of the change (\c Attach)
    const char* attach_what = nullptr;
    //! the arguments that the store stores, recorded under the lock of the entry of the pin table once the store has
    //! checked them (the caller keeps them while the pin is held)
    const QoreListNode* rec_args = nullptr;
    //! the values that the store stores (see \c rec_args)
    const QoreValue* rec_values = nullptr;
    size_t rec_count = 0;
    //! the stores pinned in the same entry of the pin table
    QoreRegisteredStore* pin_prev = nullptr;
    QoreRegisteredStore* pin_next = nullptr;

    friend struct QoreRegisteredStorePinStripe;
    friend int qore_registered_store_mark(const QoreObject* obj, bool refuse_governed_attach,
        void (*mark)(qore_object_private* opriv, void* arg), void* arg, std::vector<QoreValue>* recorded,
        std::string* attach_desc);
    friend bool qore_registered_store_governed_attach(const QoreObject* obj, std::string* attach_desc,
        QoreGovernedAttachTest test);

    //! Links the pin, under the lock of the entry of the pin table, unless \a self is registered
    DLLLOCAL void pin();

    //! Releases the pin; \a governed_attach, if not null, marks the object as one that governed code attached code to
    //! (the description of the change) before the pin is released, so that every walk that marks the object after the
    //! pin sees the mark (qore#9569)
    DLLLOCAL void unpin(const char* governed_attach = nullptr);

    //! Records the values that the store stores on the pin, under the lock of the entry of the pin table, unless a
    //! walk marked the object since the pin; returns true in that case (the caller checks the values again, as for a
    //! registered object), false if the values were recorded, or if the object was not pinned (qore#9569)
    DLLLOCAL bool record(const QoreListNode* args, const QoreValue* values, size_t count);

    //! after a check that passed: runs the debug hook of a test (qore_dbg_set_registered_store_hook()), before the
    //! values are recorded if \a before_record
    DLLLOCAL int checked(ExceptionSink* xsink, bool before_record = false) {
#ifdef DEBUG
        return qore_dbg_run_registered_store_hook(xsink, before_record);
#else
        return 0;
#endif
    }
};

//! The pinned check of a builtin method that attaches code or storage to \a self by name, or removes what it uses,
//! with no value to mark: an import, a module load, a parse or a commit into a Program (qore#6948)
/** As QoreRegisteredStore, with the recheck made when the object goes out of scope, so that it ends the change on
    every return of the method:
    @code{.cpp}
QoreRegisteredAttach ra(self, "import a function into", xsink);
if (ra.check()) {
    return QoreValue();
}
// attach the code
    @endcode
*/
class QoreRegisteredAttach : public QoreRegisteredStore {
public:
    //! \a attaches is false for a change that attaches no code or storage (a removal: see
    //! QoreRegisteredStore::endAttach())
    DLLLOCAL QoreRegisteredAttach(const QoreObject* self, const char* what, ExceptionSink* xsink,
            bool attaches = true) : QoreRegisteredStore(self, Attach, what), what(what), xsink(xsink),
            attaches(attaches) {
    }

    //! Ends the change (see QoreRegisteredStore::endAttach())
    DLLLOCAL ~QoreRegisteredAttach() {
        if (passed) {
            endAttach(what, attaches);
        }
    }

    //! Checks the change; returns -1 if an exception was raised (nothing is changed)
    DLLLOCAL int check() {
        if (attaches && checkHandle(what, xsink)) {
            return -1;
        }
        if (QoreRegisteredStore::check(QRCK_ATTACH, nullptr, 0, what, xsink)) {
            return -1;
        }
        passed = true;
        return 0;
    }

private:
    const char* what;
    ExceptionSink* xsink;
    //! false for a removal (qore#9569)
    bool attaches;
    bool passed = false;
};

//! Marks \a obj as an object that code that a sandbox governs attached code to by name (an import, a module load, a
//! parse or a commit into a Program, by any path) when it was not registered, with the description of the change
//! and the ID of the governed Program (qore#9569)
/** Set once, never cleared: the walk of every registration that reaches the object fails
    (qore_registered_store_mark() returns -4), so that no registered object holds code that governed code
    attached.  Called with the lock of the pin table of \a obj held, before the pin of the change is released; does
    not throw (the mark is set even if the description cannot be kept)
*/
DLLLOCAL void qore_object_mark_governed_attach(const QoreObject* obj, const char* what) noexcept;

//! Returns the description of the change that marked \a obj (see qore_object_mark_governed_attach()): the change and
//! the ID of the governed Program that made it, or an empty string if it was not kept (qore#9569)
DLLLOCAL std::string qore_object_governed_attach_desc(const QoreObject* obj);

//! Returns true if code that a sandbox governs attached code to \a obj by name when it was not registered (see
//! qore_object_mark_governed_attach(); qore#9569)
DLLLOCAL bool qore_object_has_governed_attach(const QoreObject* obj);

#ifdef DEBUG
//! Returns the index of the entry of the pin table of \a obj (tests, qore#9569)
DLLLOCAL int qore_dbg_registered_store_stripe(const QoreObject* obj);

//! Returns the number of pins of \a obj in the pin table (tests)
DLLLOCAL int qore_dbg_registered_store_pins(const QoreObject* obj);
#endif

//! the IDs of the classes whose members trusted code vouched for when it shared an object (qore#8992); see
//! qore_object_private::WG_VOUCHED
typedef std::vector<qore_classid_t> qore_vouched_class_ids_t;

//! The publication generation (qore#8992): raised by a change that a check of a published value that runs, or a
//! mark that such a check left (qore_object_private::pub_checked), could miss; starts at 1
/** A check that may mark the objects that it accepts reads it before it reads anything, raises
    qore_publication_open_gen to it, and marks the objects with that value.  A change that such a check could miss (a
    write of a member of a shared object, under the object's write lock: qore_object_private::noteSharedChange(); a
    weak reference taken to a list or a hash: qore_publication_note_weak_holder()) raises it by one if a check started
    at the current generation (qore_publication_note_change()), which makes every mark of that generation invalid; it
    is raised at most once for each generation at which a check started.
*/
DLLLOCAL extern std::atomic<uint64_t> qore_publication_generation;
//! The highest publication generation at which a check of a published value that may mark objects started (qore#8992)
/** 0 before the first such check; never higher than qore_publication_generation.  See qore_publication_note_change().
*/
DLLLOCAL extern std::atomic<uint64_t> qore_publication_open_gen;
//! The highest publication generation that a mark records (qore#8992): a mark keeps 31 bits of it, so that marking
//! stops for good once the generation is higher (the checks then walk every object: fails closed, never wraps); as
//! the generation is raised at most once for each check that may mark, that takes more than 2^31 such checks
static constexpr uint64_t QORE_PUB_GEN_MAX = (uint64_t(1) << 31) - 1;

//! Raises the publication generation if a check that may mark objects started at the current one (qore#8992)
/** Called after a change that such a check could miss was made (with the write lock of the object changed held, or
    after a fence that follows the change).  qore_publication_open_gen is read before the generation: if it is lower,
    a check that starts at the current generation raises it after this read, and so reads what was changed after the
    change (it takes the object's lock, or reads after its own fence); a check that started at a lower generation
    marks nothing that is valid.  If both are equal, the generation is raised once (a compare-and-swap: a change that
    another thread made meanwhile raised it already).
*/
static inline void qore_publication_note_change() {
    uint64_t open = qore_publication_open_gen.load(std::memory_order_seq_cst);
    uint64_t gen = qore_publication_generation.load(std::memory_order_seq_cst);
    if (open == gen) {
        qore_publication_generation.compare_exchange_strong(gen, gen + 1, std::memory_order_seq_cst);
    }
}

//! Returns true if the mark of a check of a published value is valid for a check of the given kind (qore#8992): it
//! records the current publication generation, and the check of code that a sandbox governs for such a check
static inline bool qore_publication_mark_valid(uint32_t mark, bool governed) {
    uint64_t gen = qore_publication_generation.load(std::memory_order_seq_cst);
    return gen <= QORE_PUB_GEN_MAX && (mark >> 1) == static_cast<uint32_t>(gen) && (!governed || (mark & 1));
}

//! the results of qore_object_private::getMemberValuesForCheck() that are not 0 (qore#7882)
enum : int {
    QRMV_SELF_LOCKED = -1,
    QRMV_BUSY = -2,
    QRMV_NO_MEMORY = -3,
};

//! Why a marking walk could not mark the whole graph of a value (qore#7882)
enum QoreRegisteredMarkReason : int {
    QRMR_NONE = 0,
    //! the thread holds the lock of an object of the value itself
    QRMR_SELF_LOCKED,
    //! the visitor of the private data of a builtin class cannot read it now
    QRMR_PRIVATE_DATA,
    //! the visitor of the private data of a builtin class cannot read it now, as another thread holds its lock
    QRMR_PRIVATE_DATA_BUSY,
    //! the thread holds the lock of a variable that a closure of the value captured
    QRMR_CLOSURE_LOCKED,
    //! an allocation failed
    QRMR_OUT_OF_MEMORY,
    //! the thread was cancelled or interrupted, or, for code that a sandbox governs, reached a limit of its sandbox
    QRMR_CANCELLED,
    //! another thread holds the lock of an object, and the thread holds a lock that it cannot release to wait for it
    QRMR_BUSY,
    //! another thread changed the member written while the thread waited for the lock of an object of the value
    QRMR_CHANGED,
    //! another walk marked the object again while the thread read it on demand (qore#7882)
    QRMR_CONCURRENT,
    //! the object was registered after the lvalue that holds it took its lock, which the thread cannot release here
    QRMR_LVALUE_LOCKED,
    //! a checked walk (the read on demand of a governed caller) found a value that a governed registration refuses
    QRMR_NOT_DETACHED,
    //! a checked walk found private data with no rule for the registration checks, which a governed registration refuses
    QRMR_NO_RULE,
    //! the value holds a reference (as an element or a member, or one that a closure captured) to storage that cannot
    //! be registered (a global variable; QoreRegisteredMarkFailure::reference_storage describes it), whose later writes
    //! would not be checked (qore#9043)
    QRMR_REFERENCE,
    //! the contents of a queue that a checked walk checks are nested more deeply than the depth bound of the check
    //! (qore#6947)
    QRMR_TOO_DEEP,
    //! a checked walk visited more graph nodes than the node bound of a governed registration (qore#6947)
    QRMR_TOO_MANY_NODES,
    //! a walk visited more values than the value bound of every walk (qore#6947)
    QRMR_TOO_MANY_VALUES,
    //! the value holds a weak reference to a list or a hash that the walk did not also reach through a strong
    //! reference: the list or hash cannot be marked, so a change made to it through another reference would not be
    //! checked (qore#6948)
    QRMR_WEAK_TARGET,
    //! the value holds a weak reference to a list or a hash that code that a sandbox governs made (qore#9599)
    QRMR_WEAK_SANDBOX_MADE,
    //! the value is or holds an object of a class that sandboxed code declared, which no registration accepts, also
    //! one of host code: its methods run the code of a sandboxed Program (qore#6948)
    QRMR_SANDBOX_CLASS,
    //! the value is or holds a closure or call reference whose code is a sandboxed Program's, which no registration
    //! accepts, also from host code: it would run that code for every user of the registry (qore#6948)
    QRMR_SANDBOX_CODE,
    //! a builtin method of the thread itself (code that its store runs) is storing a value in an object of the value
    //! that it did not check, as the object was not registered when it started (qore#6948, qore#9569; see
    //! QoreRegisteredStore)
    QRMR_STORE_PENDING,
    //! code that a sandbox governs attached code to an object of the value by name (an import, a module load, a parse
    //! or a commit into a Program) when it was not registered, or is making such a change or a removal now: no
    //! registration accepts it (qore#9569; see qore_object_mark_governed_attach()); not a busy state: the change
    //! cannot be made again (but once a removal that governed code is making has ended)
    QRMR_GOVERNED_ATTACH,
    //! a store of code that no sandbox governs in a registered object or variable: a value that a registration of such
    //! code refuses for itself (QoreRegisteredMarkFailure::class_name describes it; qore#9346)
    QRMR_STORE_REFUSED,
    //! a store of code that no sandbox governs waited too often for locks of the new value that other threads hold
    //! (qore#9346; QoreRegisteredWaitBound)
    QRMR_WAIT_TIMEOUT,
};

//! Returns true if a marking walk failed at one of its bounds (qore#6947)
static inline bool qore_registered_mark_failure_is_bound(QoreRegisteredMarkReason reason) {
    return reason == QRMR_TOO_DEEP || reason == QRMR_TOO_MANY_NODES || reason == QRMR_TOO_MANY_VALUES;
}

//! The reason why a marking walk could not mark the whole graph of a value (qore#7882)
struct QoreRegisteredMarkFailure {
    QoreRegisteredMarkReason reason = QRMR_NONE;
    //! the class of the object that could not be read, if any (for QRMR_NOT_DETACHED: the value refused; for
    //! QRMR_SANDBOX_CLASS: the class of the object refused)
    std::string class_name;
    //! for QRMR_NOT_DETACHED, QRMR_SANDBOX_CLASS and QRMR_SANDBOX_CODE: the value refused is the one that the walk was
    //! made for, not one that it holds
    bool self = false;
    //! for QRMR_REFERENCE: the description of the storage that the reference designates (a string literal, ex: "a
    //! global variable"), or nullptr
    const char* reference_storage = nullptr;
    //! for QRMR_GOVERNED_ATTACH: the change that governed code made and its Program (see
    //! qore_object_governed_attach_desc())
    std::string cause;
};

//! The walk that marks the whole graph of values as registered, each object before it reads what it holds, before
//! host code stores them in a registered object or registers them (QoreRegisteredGraphMarker; qore#7882)
/** It is bounded only by the values that it visits in all (QRMR_TOO_MANY_VALUES; a checked walk also by its graph
    nodes, QRMR_TOO_MANY_NODES): it fails at the first part of the graph that it cannot read (see
    QoreRegisteredMarkReason), and the objects that it marked stay marked (over-marking).  Created with
    qore_registered_mark_walk_new().
*/
class QoreRegisteredMarkWalk {
public:
    DLLLOCAL virtual ~QoreRegisteredMarkWalk() = default;

    //! Adds a value to walk; may throw std::bad_alloc
    DLLLOCAL virtual void addValue(const QoreValue v) = 0;

    //! Accepts a weak reference to a list or a hash of the values walked whose target another member of the object
    //! that run() is given as locked (the members other than \a member, read under its lock when the walk ends) holds
    //! through a strong reference of lists and hashes: the object is registered, so the target is part of the
    //! registered graph, whose changes are checked (qore#6948); may throw std::bad_alloc
    DLLLOCAL virtual void acceptWeakTargetsOfLockedObject(const std::string& member) = 0;

    //! Accepts a weak reference of the values walked to a list or a hash that \a v, the registered value that the
    //! change replaces, or a list or a hash that it holds, designates through a weak reference already (qore#9599)
    /** The registration or the write that stored that weak reference checked it; the walk reads the new value only, not
        the rest of the registered value, which can hold the target.  \a v is not referenced: the caller keeps it while
        run() uses it, and serializes its changes; \a more: in addition to the values given before, which \a v replaces
        otherwise; may throw std::bad_alloc
    */
    DLLLOCAL virtual void acceptWeakTargetsOfOriginal(const QoreValue v, bool more) = 0;

    //! Walks and marks
    /** @param locked the object whose write lock the thread holds (an lvalue write of a member of it), or nullptr; it
        is not read (its member's new value is what the walk is made for)
        @param no_wait true if the thread holds a lock (always with \a locked): the walk takes no lock that another
        thread holds, and returns 1 for the first object whose lock it would wait for; the caller releases its lock,
        waits for that object's lock (takeBlocked()) and runs the walk again, or fails; the values that the walk read
        are then released only with release(), as their release can run a destructor

        @return 0 if the graph is marked, -1 if it cannot be (failure()), 1 if the walk would wait for a lock (see
        \a no_wait)
    */
    DLLLOCAL virtual int run(const qore_object_private* locked, bool no_wait) noexcept = 0;

    //! Waits, with no lock held, for the lock that the walk would have waited for, after run() returned 1
    DLLLOCAL virtual void waitBlocked() noexcept = 0;

    //! Describes what the walk would wait for after run() returned 1 (ex: "an object of class 'X'")
    DLLLOCAL virtual std::string blockedDesc() const = 0;

    //! Returns true after run() returned 1 if the walk would wait for the lock of the private data of a builtin class,
    //! which the calling thread can hold itself (it cannot be told), so waitBlocked() only pauses (qore#9346)
    DLLLOCAL virtual bool blockedByPrivateData() const = 0;

    //! The reason why the walk cannot mark the graph, after run() returned -1
    DLLLOCAL virtual const QoreRegisteredMarkFailure& failure() const = 0;

    //! Releases the values that the walk keeps; the exceptions of the destructors that it runs go to \a xsink
    DLLLOCAL virtual void release(ExceptionSink* xsink) noexcept = 0;
};

//! Creates a marking walk; \a governed: for code that a sandbox governs, whose sandbox limits stop it (otherwise
//! the walk is library work, which only a cancellation or an interrupt of the thread stops); may throw std::bad_alloc
//! \a checked: every object that the walk marks or reads, every call reference and every reference that it finds, and
//! the contents of the queues that it reads, must pass the tests that a governed registration makes, or the walk fails
//! (QRMR_NOT_DETACHED): for the reads on demand of governed code (qore#7882)
//! \a what and \a class_name: the registration or change that the walk is made for, which the mark trace logs
//! (QORE_REGISTERED_MARK_TRACE; nullptr if none is known)
//! \a host_store: the walk is made for a store of code that no sandbox governs in a registered object or variable: it
//! then reads and tests what the check of a registration of such code does (the values that the private data of every
//! builtin class with a visitor holds, but not the contents of a queue, and the origin of call references), and fails
//! for a value that such a registration refuses (QRMR_STORE_REFUSED; qore#9346)
DLLLOCAL QoreRegisteredMarkWalk* qore_registered_mark_walk_new(bool governed, bool checked = false,
        const char* what = nullptr, const char* class_name = nullptr, bool host_store = false);

//! Bounds the waits of a store in a registered object or variable for locks that its marking walk needs (qore#9346)
/** A store releases the lock of its lvalue, waits and walks on, as often as the walk finds a lock held by another
    thread; without a bound, threads that keep taking the locks of the value could keep the store from ever ending.
    The wait for the lock of private data is bounded more tightly, as the calling thread can hold that lock itself.
*/
class QoreRegisteredWaitBound {
public:
    //! the longest time in milliseconds in which a store starts another wait
    static constexpr int64 MaxWaitMs = 10000;
    //! the longest time in milliseconds in which a store waits for the lock of private data
    static constexpr int64 MaxPrivateDataWaitMs = 1000;

    //! Returns true if the store may wait again for what \a walk would wait for; called before each wait
    DLLLOCAL bool mayWait(const QoreRegisteredMarkWalk& walk);

private:
    //! the times of the first wait and of the first of the current run of waits for private data, or -1
    int64 start = -1;
    int64 pd_start = -1;
};

//! Returns the description of the reason why a marking walk could not mark a graph
DLLLOCAL std::string qore_registered_mark_failure_desc(const QoreRegisteredMarkFailure& fail);

//! Raises SANDBOX-REGISTRATION-ERROR for a change of an object of class \a class_name (or a registration if it is
//! nullptr) that was not made because the graph of its value could not be marked; \a what: the change
DLLLOCAL void qore_registered_raise_mark_error(const QoreRegisteredMarkFailure& fail, const char* what,
        const char* class_name, ExceptionSink* xsink) noexcept;

//! Marks the graphs of \a values as registered (qore#7882)
/** With \a no_wait false, the thread holds no lock of an object, and the walk waits for the locks of the objects
    that it reads; with \a no_wait true, the thread holds a lock that it cannot release (the lock of an lvalue), and
    an object whose lock another thread holds makes the walk fail (QRMR_BUSY).

    \a what and \a class_name: see qore_registered_mark_walk_new()

    \a recorded: if not nullptr, gets a reference to each value that a store of a builtin method of another thread
    recorded on the pin of an object marked (see qore_registered_store_mark()): the walk marks them, and a registration
    checks them too, as they may not be in the object yet when it is checked again (qore#9569); also set if the walk
    fails

    \a host_store: see qore_registered_mark_walk_new(); not with \a checked; with \a governed only for a value that a
    registered object hands out, which keeps the limits of the caller's sandbox (qore#9346)

    @return 0 if the graphs are marked, -1 if not (\a fail says why; the objects marked stay marked)
*/
DLLLOCAL int qore_sandbox_mark_registered_values(const QoreValue* values, size_t count, bool governed,
        QoreRegisteredMarkFailure& fail, ExceptionSink* xsink, bool no_wait = false, bool checked = false,
        const char* what = nullptr, const char* class_name = nullptr,
        std::vector<QoreValue>* recorded = nullptr, bool host_store = false) noexcept;

//! The members of a registered object that a change stores values in; no target if \a obj is nullptr (qore#9599)
/** A weak reference in the values to a list or a hash that another member of the object holds, or that the members
    replaced had a weak reference to, is accepted as for an assignment to a member.  A type of its own, as a pointer
    converts to the bool parameters beside it without a warning.
*/
struct QoreRegisteredStoreTarget {
    const qore_object_private* obj = nullptr;
    //! the member stored, or nullptr for a merge of the members that the hashes of the values have
    const char* member = nullptr;

    QoreRegisteredStoreTarget() = default;

    explicit QoreRegisteredStoreTarget(const qore_object_private* obj, const char* member = nullptr) : obj(obj),
            member(member) {
    }
};

//! Marks the graphs of \a values before a change stores them in a registered object of class \a class_name, or a
//! registration registers them (\a class_name nullptr); see qore_sandbox_mark_registered_values() (qore#7882)
/** The thread holds no lock of an object.

    \a target: the registered object whose members the change stores the values in, if any (qore#9599)

    A store of code that no sandbox governs also refuses the values that a registration of that code refuses
    (qore#9346), but for \a task: the values of a submission of work in an update scope that exempts it (see
    qore_object_private::registeredCallerDecision()), whose task runs under the sandbox that it captured (qore#8245)

    @return 0 if the graphs are marked, -1 with SANDBOX-REGISTRATION-ERROR raised if not (the change is not made)
*/
DLLLOCAL int qore_registered_mark_before_store(const QoreValue* values, size_t count, bool governed,
        const char* what, const char* class_name, ExceptionSink* xsink, const QoreRegisteredStoreTarget& target = {},
        bool no_wait = false, bool task = false) noexcept;

//! Returns true if the calling code may change \a p as if no registration had accepted it as a handle (qore#9790)
/** That is code that no sandbox governs, the code of an update scope of \a self (the Program object, or nullptr), and the
    Program's own code (see qore_program_own_or_host_call()); fails closed
*/
DLLLOCAL bool qore_program_change_allowed(const QoreObject* self, const QoreProgram* p);

//! Refuses a store of code or of an object in a Program that a process-wide registration accepted as a handle to code
//! that a sandbox governs (qore#9790)
/** The registration does not mark such a Program as registered, as its contents are its own, but a callback, a global
    variable or another value that such code stores in it would run or be used for whoever reaches the Program through
    the registry, as code attached by name would (see QoreRegisteredStore::checkHandle()).  Refused are an object, a
    closure or call reference and a reference, also in a list or a hash; plain data passes.  Not refused: a store of
    code that no sandbox governs, and one that the Program's own code makes, with a method of the Program object or
    with a function that changes the calling Program (set_global_var_value(), for example).  The code that makes the
    call decides, not the Program that the call runs in: such a function that other code calls through the Program
    (Program::callFunction(), Program::getCallReference()) is checked as the methods are.

    A store that such code makes before a registration accepts the Program is made, but no registration accepts the
    Program as a handle after it, as after an attach by name (qore_program_private::noteGovernedStore()).

    Called right before the store, after the other checks of the method.

    @param self the Program object that the method was called on, or nullptr if it is not known (a ProgramControl)
    @param p the Program changed
    @param args the arguments of the method, with the values to store
    @param what the change, phrased for an object (ex: \c "set a global variable of")
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the store is refused

    @return 0 if the store is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_program_check_governed_store(const QoreObject* self, QoreProgram* p, const QoreListNode* args,
        const char* what, ExceptionSink* xsink);

//! As qore_program_check_governed_store(), for one value, of a builtin that has entered the Program (qore#9790)
/** @param p the Program that holds the value, not that of the calling code
    @param writer the Program of the code that asks for the store: judged itself if it is another Program than \a p, as
    the calling code of \a p if it is \a p or nullptr
    @param val the value to store
    @param what the change, phrased for an object
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the store is refused

    @return 0 if the store is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_program_check_governed_store_value(QoreProgram* p, const QoreProgram* writer, const QoreValue& val,
        const char* what, ExceptionSink* xsink);

//! As qore_program_check_governed_store(), for a change that attaches code to the Program or opens it to other code,
//! whatever its arguments: a module load by a function, or a global variable shared with another Program (qore#9790)
/** Refused after a registration; before it, the change is made, and no registration accepts the Program as a handle
    after it.  The methods of the Program class that load modules use QoreRegisteredAttach, which needs the object.

    @param p the Program changed
    @param what the change, phrased for a Program (ex: \c "load a module in")
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the change is refused

    @return 0 if the change is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_program_check_governed_change(QoreProgram* p, const char* what, ExceptionSink* xsink);

//! As the check of Program::parse(), for the parse() function, which changes the calling Program (qore#9790)
/** Refused only after a registration: a Program that code that a sandbox governs parses into before it is a sandboxed
    Program, which a registration accepts as a handle, as after Program::parse().  Host code may also parse when it
    acts for code that a sandbox governs (see qore_program_check_governed_text())

    @return 0 if the parse is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_program_check_governed_parse(QoreProgram* p, ExceptionSink* xsink);

//! As qore_program_check_governed_store(), for text that becomes code of the Program or that gives other code access to
//! its data, or that stores in it: an expression with a closure, a reference or an assignment (qore#9790)
/** Host code may add text also when it acts for code that a sandbox governs, unlike a store: an application compiles the
    code of its tenants so, and decides itself what it compiles where (see qore_unrestricted_code_makes_call())

    @param p the Program changed
    @param what the change, phrased for a Program (ex: \c "create an expression with a closure, a reference or an
    assignment in")
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the change is refused

    @return 0 if the change is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_program_check_governed_text(QoreProgram* p, const char* what, ExceptionSink* xsink);

//! As qore_program_check_governed_store(), for a change through the debugging API that lasts or that moves the code of
//! the Program: a debugger, a breakpoint, a data breakpoint or the next statement of a thread (qore#9790)
/** Refused whatever its arguments, after a registration; before it, the change is made, and no registration accepts the
    Program as a handle after it

    @param p the Program changed
    @param what the change, phrased for a Program (ex: \c "attach a debugger to")
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the change is refused

    @return 0 if the change is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_program_check_governed_debug(QoreProgram* p, const char* what, ExceptionSink* xsink);

//! Returns true if \a pd is the private data of a Program (\a cid) that is sandboxed (qore#6948)
DLLLOCAL bool qore_private_data_is_sandboxed_program(qore_classid_t cid, const AbstractPrivateData* pd);

#ifdef DEBUG
//! Sets the code that the next store of a Promise of the calling thread runs once, after the value is checked for the
//! Promise and its Future and before the state is set under the lock of the Future (tests, qore#6948)
DLLLOCAL void qore_dbg_set_promise_store_hook(ResolvedCallReferenceNode* hook);
//! Sets the code that the next builtin method of the calling thread that stores values in an object runs once, after
//! it checked them and before it stores them, with the object pinned if it was not registered (QoreRegisteredStore;
//! tests, qore#6948); \a before_record: before the store records its values on its pin, so that a walk that marks
//! the object then does not see them (qore#9569)
DLLLOCAL void qore_dbg_set_registered_store_hook(ResolvedCallReferenceNode* hook, bool before_record = false);
//! Sets the code that the next registration check of the calling thread runs between its walk and its mark (tests)
DLLLOCAL void qore_dbg_set_registration_mark_hook(ResolvedCallReferenceNode* hook);
//! Sets the code that the governed registration checks of the calling thread run after each walk after the first,
//! until it is cleared (tests, qore#7882)
DLLLOCAL void qore_dbg_set_registration_second_walk_hook(ResolvedCallReferenceNode* hook);
//! Sets the code that the registration checks of the calling thread run with each object whose members they have read,
//! before they check them, until it is cleared (tests, qore#7882)
DLLLOCAL void qore_dbg_set_registration_check_hook(ResolvedCallReferenceNode* hook);
//! Makes the next checkpoint of a check of the values of a governed change in the calling thread stop it, as a limit
//! of the sandbox would (DEBUG-CHANGE-CHECK-STOP; tests, qore#7882)
DLLLOCAL void qore_dbg_registered_change_check_stop_next(int skip = 0);
//! Returns the checks of the changes of registered objects that the calling thread made (tests, qore#7882)
DLLLOCAL int64 qore_dbg_registered_change_check_count_get();
//! Sets the code that the marking walk of registered objects of the calling thread runs with each object that it
//! marked, before it reads what the object holds (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_set_registration_contents_hook(ResolvedCallReferenceNode* hook);
//! Runs the code set with qore_dbg_set_registration_mark_hook(), if any, once: a merge runs it before it takes the
//! lock of the object that it merges into (DEBUG builds; qore#7882); returns true if it ran code
DLLLOCAL bool qore_dbg_run_registration_mark_hook(ExceptionSink* xsink);
//! Makes the next store of the C++ member-write API of a registered object by code that no sandbox governs fail after
//! the walk that marked its value (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_set_registered_store_fails();
//! Returns true once after qore_dbg_set_registered_store_fails() (DEBUG builds; qore#7882)
DLLLOCAL bool qore_dbg_registered_store_fails_once();
//! Makes the next marking walk that runs with a lock held take the lock of the first object that it reads as held by
//! another thread (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_set_registration_walk_busy_once();

//! Makes the marking walks of the thread that run with a lock held find the first object that they read locked by
//! another thread until \a ms milliseconds have passed, or its private data with \a private_data (DEBUG builds;
//! qore#9346)
DLLLOCAL void qore_dbg_set_registration_walk_busy_for(int64 ms, bool private_data);
class File;
//! Runs \a code with the lock of \a f held that a read holds while it blocks (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_file_with_io_lock(File* f, const ResolvedCallReferenceNode* code, ExceptionSink* xsink);
//! Makes the next walk of the thread that runs with a lock held take the lock of the captured variable at \a index of
//! the first closure that it reads as held by another thread (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_set_closure_capture_busy(int index, ResolvedCallReferenceNode* code = nullptr);
//! Makes the \a n th read of the thread of a variable that a reference of a value designates, by a walk that takes
//! no lock that another thread holds (a marking walk that runs with a lock held, or the check of a publication), take
//! its lock as held by another thread; 0 for none (DEBUG builds; qore#9043)
DLLLOCAL void qore_dbg_set_reference_target_busy(int n);
//! Makes the \a n-th try-lock of the next publication of the thread (qore_freeze_published_objects()) report the lock
//! as held by another thread; 0 for none (DEBUG builds; qore#6945); with \a skip, of the publication that follows the
//! next \a skip top-level publication calls of the thread, which run without it (qore#8245)
DLLLOCAL void qore_dbg_publication_busy_next(int n, int skip = 0);
//! Makes the next publication of the thread (qore_freeze_published_objects() or the process-shared commit of a lazy
//! value), if it is governed, fail to resolve its publisher (\a what 1) or compare each detached object as one with no
//! recorded creator (\a what 2); 0 for none; the next publication takes it, governed or not (DEBUG builds; qore#8574)
DLLLOCAL void qore_dbg_publication_resolve_fail_next(int what);
//! Overrides the graph-node limit of publication and detached-value walks for testing; 0 restores the default
//! (1,000,000) (DEBUG builds; qore#6947)
DLLLOCAL void qore_dbg_publication_node_limit(int64 limit);
//! Overrides the value bound (QoreDetachedValueCheck::MaxSteps) of the registration and publication walks for
//! testing; 0 restores the default (DEBUG builds; qore#6947)
DLLLOCAL void qore_dbg_registration_step_limit(int64 limit);
//! Returns the number of publication check walks performed in the process, optionally resetting the counter to 0
//! (DEBUG builds; qore#6947)
DLLLOCAL int64 qore_dbg_publication_walk_count(bool reset);
//! Returns true once after qore_dbg_set_registration_walk_busy_once() (DEBUG builds; qore#7882)
DLLLOCAL bool qore_dbg_registration_walk_busy_once();

//! Returns true while qore_dbg_set_registration_walk_busy_for() makes the walks of the thread find a lock held (DEBUG
//! builds; qore#9346)
DLLLOCAL bool qore_dbg_registration_walk_busy_now(bool private_data);
//! Sets the code that an lvalue write of a registered object runs with the object's lock released while it waits for
//! the lock of an object of its value (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_set_registered_write_wait_hook(ResolvedCallReferenceNode* hook);
//! Runs the code set with qore_dbg_set_registered_write_wait_hook(), if any, once (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_run_registered_write_wait_hook(ExceptionSink* xsink);
//! Sets the code that a write through a weak reference into a registered graph runs after the graph of the change has
//! been marked and before the change is compared and made, with the locks of the lvalue held (DEBUG builds; qore#9670)
DLLLOCAL void qore_dbg_set_registered_write_commit_hook(ResolvedCallReferenceNode* hook);
//! Runs the code set with qore_dbg_set_registered_write_commit_hook(), if any, once (DEBUG builds; qore#9670)
DLLLOCAL void qore_dbg_run_registered_write_commit_hook(ExceptionSink* xsink);
//! Makes the host marking walks of the thread ignore qore_object_private::created_detached, so that a test shows that
//! the condition decides on its own (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_set_ignore_created_detached(bool ignore);
//! Makes governed and checked marking walks of the thread skip the bound object of a callback as a host walk does, so
//! that a test shows that the restriction to host walks decides on its own (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_set_skip_in_any_walk(bool skip);
//! Makes the host marking walks of the thread ignore the registration test of a callback's bound object itself, so
//! that a test shows that the condition decides on its own (DEBUG builds; qore#7882)
DLLLOCAL void qore_dbg_set_ignore_object_test(bool ignore);
//! Runs the code with the member lock of the object held for writing, as one member write of another thread holds it,
//! and releases it on every exit (DEBUG builds, tests only; qore#6947)
DLLLOCAL void qore_dbg_object_with_write_lock(QoreObject* obj, const ResolvedCallReferenceNode* code,
        ExceptionSink* xsink);
#endif

//! the private:internal members of an object, per class, keyed by the class ID of the class that declares them
/** The class ID is the identity of the class: the copies of a class imported into other Programs share it, and a class
    with the same name and signature as another one (whose signature hash is the same) has its own (qore#7036)
*/
typedef std::map<qore_classid_t, QoreHashNode*> cdmap_t;

//! the private:internal members of an object, one hash for each class context that has any (qore#6929)
/** The hash of the first class context is kept in the set itself: most objects with private:internal members have
    them in one class of their hierarchy, and need no map then; the map holds the hashes of the other class contexts.
    The hashes are owned.  An object allocates its set when it gets its first private:internal member and holds it
    with one pointer (qore_object_private::internal_data), so that an object without any is laid out and deleted as
    before; the object's lock guards the set.  Design from hoppy/qore's branch perf/6929-inline-internal-data, keyed
    by the class ID (qore#7036).
*/
class QoreInternalDataSet {
public:
    DLLLOCAL QoreInternalDataSet() = default;

    QoreInternalDataSet(const QoreInternalDataSet&) = delete;
    QoreInternalDataSet& operator=(const QoreInternalDataSet&) = delete;

    DLLLOCAL ~QoreInternalDataSet() {
        // released with release() first (the members of a deleted object)
        assert(!first);
        assert(!more);
    }

    //! returns true if there are no hashes
    DLLLOCAL bool empty() const {
        return !first;
    }

    //! returns the hash of the class context with the given class ID, or nullptr
    /** out of line: the member accesses that inline the test of the object's set for it (qore_object_private::
        getInternalData()) keep the code that they had with the map of class contexts (qore#6929)
    */
    DLLLOCAL QoreHashNode* find(qore_classid_t id) const;

    //! adds the hash of a class context that has none; takes its reference only when it returns
    /** can throw std::bad_alloc when it allocates the map of further class contexts or its node; the set is then
        unchanged (an empty map that it allocated is kept), and the caller still owns the hash
    */
    DLLLOCAL void insert(qore_classid_t id, QoreHashNode* h) {
        assert(!find(id));
        if (!first) {
            first_id = id;
            first = h;
            return;
        }
        if (!more) {
            more = new cdmap_t;
        }
        more->insert(cdmap_t::value_type(id, h));
    }

    //! calls f(id, hash) for each hash in the order of the class IDs; stops and returns true when f returns true
    /** the order is that of a map of all the hashes, as before the first one was kept inline: it is the order in
        which the members of a deleted object are released, which a script sees in the order of the destructors of
        their values
    */
    template <typename F>
    DLLLOCAL bool forEach(F f) const {
        if (!first) {
            return false;
        }
        bool first_done = false;
        if (more) {
            for (auto& i : *more) {
                if (!first_done && first_id < i.first) {
                    first_done = true;
                    if (f(first_id, first)) {
                        return true;
                    }
                }
                if (f(i.first, i.second)) {
                    return true;
                }
            }
        }
        return !first_done && f(first_id, first);
    }

    //! clears and releases the hashes (the members of a deleted object)
    /** inline for the empty set, as every deleted object releases its set, and most have no private:internal member
    */
    DLLLOCAL void release(ExceptionSink* xsink) {
        if (first) {
            releaseIntern(xsink);
        }
        assert(!more);
    }

    //! makes this empty set a shallow copy of \a old (issue #3901: the copy method of an object)
    DLLLOCAL void copyFrom(const QoreInternalDataSet& old);

private:
    //! clears and releases the hashes of a set that has any
    DLLLOCAL void releaseIntern(ExceptionSink* xsink);

    //! the class ID of the class context of first
    qore_classid_t first_id = 0;
    //! the hash of the first class context, or nullptr if the set is empty
    QoreHashNode* first = nullptr;
    //! the hashes of the other class contexts, or nullptr
    cdmap_t* more = nullptr;
};

/*
  Qore internal class data is stored against the object with this data structure
  against its qore_classid_t (class ID).  In a class hierarchy, for private data
  that is actually a C++ subclass of Qore parent classes, then we save the same
  private data against the qore class IDs of the parent classes, but we set the
  flag to true, meaning that we will not delete the private data when
  the parent classes' destructors are run, but rather only when the subclass that
  actually owns data has its turn to destroy private object data.

  So basically, the second boolean flag just means - does this class ID actually
  own the private data or not - if it's false, then it does not actually own the data,
  but is compatible with the data, so parent class builtin (C++) methods will get
  passed this private data as if it belonged to this class and as if it were saved
  directly to the object in the class' constructor.

  please note that this flag is called the "virtual" flag elsewhere in the code here,
  meaning that the data only "virtually" belongs to the class
 */
typedef std::pair<AbstractPrivateData*, bool> private_pair_t;

// mapping from qore class ID to the object data
typedef std::map<qore_classid_t, private_pair_t> keymap_t;

//! called when an object releases private data or hands it out, before it can be dereferenced
/** A Program reports its user code to the garbage collector through the object that holds it; the object stops
    reporting it here, on every path that releases the Program (issue #5590; see
    qore_program_private::clearScanHolder()).
*/
DLLLOCAL void qore_object_private_data_released(qore_classid_t key, AbstractPrivateData* pd);

// for objects with multiple classes, private data has to be keyed
class KeyList {
private:
    keymap_t keymap;

public:
    DLLLOCAL AbstractPrivateData* getReferencedPrivateData(qore_classid_t key) const {
        keymap_t::const_iterator i = keymap.find(key);
        if (i == keymap.end()) {
            return nullptr;
        }

        AbstractPrivateData* apd = i->second.first;
        if (!apd) {
            return nullptr;
        }
        apd->ref();
        return apd;
    }

    DLLLOCAL bool checkData(qore_classid_t key) const {
        return keymap.find(key) != keymap.end();
    }

    //! returns the private data of the class \a key without a reference, for a caller that holds the lock of the
    //! object (qore#6948)
    DLLLOCAL AbstractPrivateData* peekPrivateData(qore_classid_t key) const {
        keymap_t::const_iterator i = keymap.find(key);
        return i == keymap.end() ? nullptr : i->second.first;
    }

    //! gives references to the private data with their class IDs (qore#7745), not the virtual entries of base classes,
    //! which share the private data of the class that created it; each entry is referenced once it is in the vector,
    //! so that the caller releases every entry given, also when an allocation fails
    DLLLOCAL void getReferencedEntries(std::vector<std::pair<qore_classid_t, AbstractPrivateData*>>& entries) const {
        for (const auto& i : keymap) {
            if (!i.second.first || i.second.second) {
                continue;
            }
            entries.push_back({i.first, i.second.first});
            i.second.first->ref();
        }
    }

    //! returns true if \a pred returns true for the class ID of an entry of private data, not counting the virtual
    //! entries of base classes (qore#7882)
    DLLLOCAL bool anyEntry(bool (*pred)(qore_classid_t)) const {
        for (const auto& i : keymap) {
            if (i.second.first && !i.second.second && pred(i.first)) {
                return true;
            }
        }
        return false;
    }

    DLLLOCAL void addToString(QoreString* str) const {
        for (keymap_t::const_iterator i = keymap.begin(), e = keymap.end(); i != e; ++i)
            str->sprintf("%d=<%p>, ", i->first, i->second.first);
    }

    //! Releases the private data that the destructors have not taken, when the object \a obj is deleted
    /** The list is empty at the ordinary deletion, as the default destructor of a builtin class takes the private data
        too (except for QoreClass::setReleasePrivateDataAfterDestructors()).  The list is searched, instead of a flag
        for a destructor that was not run, as a constructor can still set private data while another thread deletes the
        object and the turn of the class's destructor has passed.
    */
    DLLLOCAL void derefAll(QoreObject* obj, ExceptionSink* xsink) const {
        for (const auto& i : keymap) {
            if (!i.second.second && i.second.first) {
                releaseWithoutDestructor(obj, xsink);
                break;
            }
        }
        derefTold(xsink);
    }

    //! Releases the private data that knows already that the object is deleted
    /** Private data that is set after the object was marked deleted is in a list of its own: it is told when it is set,
        and released here with the last reference to the object (see qore_object_private::setPrivate())
    */
    DLLLOCAL void derefTold(ExceptionSink* xsink) const {
        for (keymap_t::const_iterator i = keymap.begin(), e = keymap.end(); i != e; ++i) {
            if (!i->second.second && i->second.first) {
                qore_object_private_data_released(i->first, i->second.first);
                i->second.first->deref(xsink);
            }
        }
    }

    //! Calls AbstractDestructorPrivateData::objectReleased() for each private data that has it; the destructor of a
    //! builtin class takes the private data of the class from the list, so what is still there was not told: no
    //! destructor was run (the constructor failed), or the call of the destructor was refused
    /** Does the same for the classes whose private data has a public type without this interface: a controller that
        continues a poll operation cancels it, and a Socket or an HTTPClient is closed, as after the destructor

        @param obj the object, which is marked as deleted; no lock of it is held
        @param xsink for the exceptions of the values that are released
        @param only if not nullptr, only the private data of this class is told
    */
    DLLLOCAL void releaseWithoutDestructor(QoreObject* obj, ExceptionSink* xsink,
        const qore_classid_t* only = nullptr) const;

    DLLLOCAL AbstractPrivateData* getAndClearPtr(qore_classid_t key) {
        keymap_t::iterator i = keymap.find(key);
        //printd(5, "KeyList::getAndClearPtr this: %p, key: %d, end: %d\n", this, key, i == keymap.end());
        if (i == keymap.end() || i->second.second) {
            //printd(5, "KeyList::getAndClearPtr second: %d\n", i->second.second);
            return nullptr;
        }
        //printd(5, "KeyList::getAndClearPtr first: %p\n", i->second.first);
        // we must clear the private data when this function is called or a crash will result
        AbstractPrivateData* rv = i->second.first;
        if (rv) {
            qore_object_private_data_released(key, rv);
        }
        keymap.erase(i);
        // also erase virtual mappings that alias the same private data, so that
        // tryGetReferencedPrivateData() via a parent class ID cannot find a
        // dangling pointer after the caller derefs the returned pointer
        for (auto it = keymap.begin(); it != keymap.end(); ) {
            if (it->second.second && it->second.first == rv) {
                it = keymap.erase(it);
            } else {
                ++it;
            }
        }
        return rv;
    }

    DLLLOCAL AbstractPrivateData* getAndRemovePtr(qore_classid_t key) {
        keymap_t::iterator i = keymap.find(key);
        //printd(5, "KeyList::getAndRemovePtr this: %p, key: %d, end: %d\n", this, key, i == keymap.end());
        if (i == keymap.end() || i->second.second) {
            //printd(5, "KeyList::getAndRemovePtr second: %d\n", i->second.second);
            return 0;
        }
        AbstractPrivateData* rv = i->second.first;
        //printd(5, "KeyList::getAndRemovePtr first: %p\n", i->second.first);
        if (rv) {
            qore_object_private_data_released(key, rv);
        }
        i->second.first = 0;
        // also clear virtual mappings that alias the same private data, so that
        // tryGetReferencedPrivateData() via a parent class ID cannot find a
        // dangling pointer after the caller derefs the returned pointer
        for (auto& entry : keymap) {
            if (entry.second.second && entry.second.first == rv) {
                entry.second.first = nullptr;
            }
        }
        return rv;
    }

    DLLLOCAL void insert(qore_classid_t key, AbstractPrivateData* pd) {
        assert(pd);
        assert(keymap.find(key) == keymap.end());
        //printd(5, "KeyList::insert this: %p, key: %d, pd: %p\n", this, key, pd);
        keymap.insert(std::make_pair(key, std::make_pair(pd, false)));
    }

    DLLLOCAL void insertVirtual(qore_classid_t key, AbstractPrivateData* pd) {
        assert(pd);
        //printd(5, "KeyList::insertVirtual this: %p, key: %d, pd: %p, test: %d\n", this, key, pd,
        //    keymap.find(key) == keymap.end());
        if (keymap.find(key) == keymap.end())
            keymap.insert(std::make_pair(key, std::make_pair(pd, true)));
    }
};

class VRMutex;

//! scans the objects in a recursive set that a value removed from an object holds, directly or in its lists and hashes
/** Called after a write that removed the value from an object in a recursive set, and after the scan of that object,
    which does not reach them when the removed edge was its only path to them (#6335).
*/
DLLLOCAL void qore_scan_removed_value_objects(QoreValue v, RObject* root, ExceptionSink* xsink);

//! Marks the objects in \a v as constants of the whole process, whose members no code can change (qore#6749)
/** Called for the value of each builtin constant of the library and of binary modules (QoreNamespace::addConstant(),
    QoreClass::addBuiltinConstant()) and for the process-wide singleton objects of the library, before the objects are
    shared: one such object serves every Program and thread, so a member that one caller gave it would be read by
    every other caller, also by the code of other sandboxes.  The objects in the lists and hashes of \a v are marked
    too; only system objects (no Program owns them) are marked, as an object that a Program owns, such as one that a
    language bridge imports as a constant of a Program, is that Program's.  Adding a member to a marked object raises
    \c SYSTEM-OBJECT-ERROR (a class's member write gate, which owns the storage of its undeclared members, is
    evaluated first).
*/
DLLLOCAL void qore_object_mark_process_constant(QoreValue v);

//! Returns true if an object that a write removed from \a root needs a scan of its own after the root's (#6335)
/** Not if it is in no recursive set, nor if the removed value holds its only reference (it is freed when the value is
    released), nor if the root's scan reached it (it is in the root's valid set).

    The sets are compared by their pointers with no lock; a set is read only under the root's rsection, which keeps
    it alive (RObject::hasInValidSet()): another thread can recompute the root's set and free the one loaded here
    (#6792).
*/
DLLLOCAL bool qore_removed_object_needs_scan(RObject* o, RObject* root);

//! Returns 0 if the current code may delete the object, otherwise raises an exception and returns -1 (qore#6842)
/** A system constant object is never deleted, by any code: refused with \c SYSTEM-OBJECT-ERROR, as with the delete
    operator.  Sandboxed code (the code of a sandboxed Program or of a class that sandboxed code declared) at the
    enforcement level of tenant isolation may delete only an object that its sandbox owns; refused with
    \c SANDBOX-OBJECT-ACCESS-ERROR.  A shared object is checked before the owner rule: code that is restricted or acts
    for restricted code cannot delete it (\c SHARED-OBJECT-ERROR, qore#6843), whoever created it; the order is system
    object, shared object, owner.  A refused deletion leaves the object as it is.  Used by the builtin functions and
    methods that delete an object or take it over for the calling code (also by the TAKE_HARD_QORE_VALUE_OBJ_DATA()
    macro), which make no check of their own: the class context of the code that called the builtin code counts as
    well as the current one (runtime_get_caller_class()).  Also declared in QoreHashNodeIntern.h

    @param obj the object to delete
    @param action the action for the error message, such as \c "delete"
    @param xsink for the exception if the deletion is refused
*/
DLLLOCAL int qore_check_object_delete(const QoreObject& obj, const char* action, ExceptionSink* xsink);

//! Checks the functional domains that deleting an object of its class needs (the qpp class property delete_dom)
/** Raises \c INVALID-FUNCTION-ACCESS if the current code is restricted from one of them (qore#9125); the check of
    qore_check_object_delete() and of the delete operator, for the other paths that delete an object for the calling
    code (qore_check_caller_deletes_object())

    @return 0 if the deletion is allowed, -1 if not (exception raised)
*/
DLLLOCAL int qore_check_object_delete_domain(const QoreObject& obj, const char* action, ExceptionSink* xsink);

//! Deletes an object for the delete operator: refused for sandboxed code if its sandbox does not own it (qore#6842)
/** Code that is restricted or acts for restricted code cannot delete a shared object (\c SHARED-OBJECT-ERROR,
    qore#6843), checked first; then sandboxed code (the code of a sandboxed Program or of a class that sandboxed code
    declared) can delete only an object that its sandbox owns (qore_sandbox_current_code_created()); otherwise raises
    \c SANDBOX-OBJECT-ACCESS-ERROR.  A refused deletion leaves the object as it is.  The caller has checked for a
    system object, which comes first, as in qore_check_object_delete()
*/
DLLLOCAL void qore_operator_delete_object(QoreObject* o, ExceptionSink* xsink);

//! Returns true if the code that creates an object now makes the object owned by a sandbox (qore#6842)
/** @param owner_provenance set to the provenance of the object in whose method trusted class code creates the object
    (which the new object takes), if that object decides; not changed for sandboxed code
*/
DLLLOCAL bool qore_creator_is_sandbox_owner(const QoreSandboxContext*& owner_provenance);

//! Returns true if the calling code may mark objects as shared by every Program of the process
/** Code that no sandbox governs may, and so may the code of a class of a shared object in an update scope for it
    (see SandboxManager::updateSharedObject()) as long as it does not run for sandboxed code that the scope's code
    called; fails closed as qore_caller_is_sandboxed()
*/
DLLLOCAL bool qore_caller_may_share_objects();

class qore_object_private : public RObject {
public:
    //! How a write of a non-public member is checked against the sandboxed write rule (qore#6842)
    enum SandboxWrite : unsigned char {
        //! the rule is checked for the write (see checkSandboxedMemberWrite())
        SW_CHECK,
        //! a write of a member of self (the object of the method or closure whose code writes it), which is always of
        //! the class of the writing code or of a subclass of it and which the rule allows: not checked, so that the
        //! write costs nothing more than before the rule existed
        SW_SELF,
        //! the writer was checked already (with sandboxedWriterDenied(), before the object lock was taken), and the
        //! rule allows the write
        SW_ALLOWED,
        //! the writer was checked already, and the rule refuses the write
        SW_DENIED,
    };

    const QoreClass* theclass;
    //! the parameterized class type that the object was instantiated with (Box<Foo>), if any; holds a reference to a
    //! mortal derived type, as the object can outlive the Program that made it (issue #6419)
    QoreTypeRefSlot instantiated_type;
    //! OS_OK, the status of the thread running the destructor (getDestroyingStatus()), or OS_DELETED
    /** Changed under the object's write lock, but read without it where a stale value only defers a decision: by
        the dereference fast paths, and by RSet::canDelete() and the scan for the other objects of a recursive set,
        whose locks it does not hold while another thread can be deleting them.  Atomic for those reads.
    */
    std::atomic<int> status{OS_OK};

    KeyList* privateData = nullptr;
    // member data
    QoreHashNode* data;
    QoreProgram* pgm;
    //! Immutable creation context; does not retain a Program or any Qore object
    QoreSandboxContext* sandbox_provenance = nullptr;
    //! The restrictions of the code that created (or copied) an object of a class of a Program that is not a module's
    //! that inherits a builtin class, applied for the calls of its builtin methods only (QoreBuiltinOriginFrame), or
    //! nullptr (qore#7039)
    /** The class's own methods run with its Program on the stack, which decides for them (they record nothing, see
        qore_creation_origin_for()); the builtin methods that it inherits run where the creating code is not on the stack
    */
    QoreSandboxContext* builtin_origin = nullptr;
    //! The sandbox context that owns the object, or nullptr if no sandbox owns it (qore#6842)
    /** Set if sandboxed code created the object, or trusted class code directly in a method of an object that the
        sandbox that its caller is governed by owns (the object then also takes that object's provenance): then it
        is \c sandbox_provenance (not referenced again); or if trusted code transferred the object to the sandboxed
        code that it served (qore_transfer_object_to_caller()), or created it in a detached call (see
        setCreatorOwnership(); qore#7745): then it is a context of its own (referenced), which is set once and never
        changed
    */
    std::atomic<QoreSandboxContext*> sandbox_owner{nullptr};
    //! true if the object is a capability (qore#7052): an object of module code that the host's code created without
    //! restrictions; a call of one of its methods that enters the Program of its code marks the context that it
    //! enters as a grant (see ProgramThreadCountContextHelper::set() and ThreadData::CapabilityFrame); read only when
    //! a call enters another Program, never by calls within one
    bool capability_origin = false;
    //! true if the object's state is lent state (qore#7983): an object of module code that code not restricted from a
    //! domain that a host grant lends created (a lent object, an object that such an object's method creates, also of
    //! another module's class, or one created under a host grant), or a copy of such an object; the non-public state
    //! of a class that trusted code declared is not formatted, serialized or set by deserialization for code
    //! restricted from such a domain (see QoreSerializationCaller::restricts()); never read by calls
    bool lent_state = false;
    //! true if the object was created in a detached call (qore_sandbox_call_detached()) that left out the trusting
    //! sandboxes of its creator, is a copy that code that a sandbox governs made (which takes the provenance of its
    //! source instead of its own), or is a copy of such an object (qore#7882): it records no provenance of its own
    //! creation, and is still not the host's own; a walk of the host follows the edge from a registered callback to
    //! its bound object for it (see
    //! QoreRegisteredGraphMarker::skipsBoundObject()); immutable after the construction
    bool created_detached = false;
    //! true if the code of a sandboxed Program (by its flag) that no sandbox manager governed created the object, which
    //! records no provenance then (see qore_capture_sandbox_provenance()), or the object is a copy of such an object
    //! (qore#9328): it is not the host's own (see qore_object_is_sandbox_governed()); immutable after the construction
    bool created_unmanaged_sandboxed = false;
    //! true if the object is a copy that the code of a sandbox made that is not trusted, or that has an isolation
    //! domain, or a copy of such a copy (qore#9647): a publication of code that no sandbox governs refuses it as it
    //! refuses an object that such code creates, as the copy has the provenance of its source instead of its own;
    //! immutable after the construction
    /** Not derived from detached_creator, which also names the sandboxes that trusted code served when it created an
        object in a detached call: such an object is not refused for them
    */
    bool copied_by_tenant = false;
    //! the mark of the last check of a published value that the object passed (qore#8992): the publication generation
    //! at which the check started, shifted left by one, with bit 0 set for the check of code that a sandbox governs;
    //! 0 if none
    /** Valid only while the generation is unchanged (qore_publication_mark_valid()): any change that such a check could
        miss in what the object reaches (a write of a member of a shared object, a weak reference taken to a list or a
        hash) raises the generation, so that every mark is invalid at once; a later check walks the object again.  In
        the padding after the flags above, so that the object does not grow
    */
    std::atomic<uint32_t> pub_checked{0};
    //! The sandboxes that governed the code that created the object in a detached call (the context that its creation
    //! would have recorded without it), or for a copy that \c created_detached marks: those of the copying code if a
    //! sandbox governs it, else those of the source; referenced, or nullptr (qore#8574)
    /** Not the owner: host code that sandboxed code calls in a detached call creates objects that no sandbox owns;
        only a governed publication reads it, to freeze only the objects that the publisher's own sandbox created
        detached (see QorePublication); immutable after the construction
    */
    QoreSandboxContext* detached_creator = nullptr;
    //! the private:internal members by class context, or nullptr if the object has none (qore#6929); a set that the
    //! object holds is never empty
    QoreInternalDataSet* internal_data = nullptr;

    // used for garbage collection
    mutable unsigned obj_count = 0;

    mutable VRMutex gate;

    //! The number of private data containers whose values the scanner has to report for this object
    /** Changed under rlck, in the critical section of the container's own lock in which its count changes; read
        without rlck by the scan (needsScan(), scanMembers(), valuesCanChangeWithoutScan()), which only needs a value
        that was current at some point, so it is atomic and read with relaxed ordering.  A container that a scan
        misses because of a stale read has marked the edges it added (qore_dgc_value_stored()).
    */
    std::atomic<int> scan_private_data{0};

    //! A class ID registered with QoreObject::addPrivateDataScan() and the number of registrations for it
    typedef std::vector<std::pair<qore_classid_t, int>> private_data_scan_list_t;

    //! The private data that the scanner reports with AbstractScannablePrivateData::scanValues(), or nullptr
    /** Allocated by the first registration, as most objects never have one; changed and read under rlck.  Each
        registration is also counted in scan_private_data.
    */
    private_data_scan_list_t* private_data_scans = nullptr;

    bool system_object;
    //! set when the object is a constant of the whole process: its members cannot be changed (qore#6749)
    /** An object that a builtin constant of the library or of a binary module holds, and a process-wide singleton
        object of the library, is one object for every Program and thread: a member that any code gave it would be
        seen by all other code, also by the code of other sandboxes.  Set before the object is shared (see
        qore_object_mark_process_constant()) and never cleared, so it is read without a lock.
    */
    bool process_constant = false;
    //! set when the object's destruction has started; read without the object's locks as status is
    std::atomic<bool> in_destructor;
    bool recursive_ref_found;
    //! A constructor failed, or the copy methods run or did not end. Even if self was published, deletion must skip the
    //! whole destructor chain (#9100): a copy has the members of its source until its copy methods have ended
    std::atomic<bool> construction_failed{false};
    //! Set when trusted code marks the object as shared by every Program of the process (qore#6843)
    /** Code that a sandbox governs cannot then change the object's members or delete it, except for the code of a
        class of the object that runs in an update scope for it (see SandboxManager::updateSharedObject()); see
        checkSharedChange().  Set before the object is published to other Programs, and read with relaxed ordering on
        every member write.

        The byte also holds the bit of an object whose members a data breakpoint of a debugger watches
        (\c WG_WATCHED, qore#5565), the bit of a constant of the whole process (\c WG_PROCESS_CONSTANT, a copy of
        process_constant) and the bits of an object that a process-wide registration accepted (\c WG_REGISTERED and
        \c WG_REGISTERED_PENDING, qore#7882): the member writes test the byte once (\c WG_MEMBER_WRITE, see
        hasMemberWriteGate()), as they tested the flag of a shared object before, and only when a bit is set do they
        continue in the out-of-line checkSharedChangeIntern() (or the cold branch of setValueIntern()), so a write of
        an object with no bit set runs the instructions that it ran before.  See design/debugger-data-breakpoints.md.

        Declared with the other flags, in the padding before the next pointer, so that it does not make the object
        larger: every Qore object has one, and 8 more bytes take it to the next size class of the allocator (16 more
        bytes for each object; sizeof(qore_object_private) is 520 in an x86_64 Linux release build, with or without
        this byte).  The flags around it are plain members, not bit-fields, so it is a memory location of its own.
    */
    std::atomic<uint8_t> write_gate{0};

    //! More flags of the object, beside write_gate, whose bits are all taken: set once, never cleared
    /** In the padding before the next pointer (no object grows).  The flags:
        - 1, 2: AG_* (qore#9569): whether code that a sandbox governs attached code to the object; they change no write
          and no share state, so no member write tests them
        - 4: AG_REGISTERED_HANDLE (qore#9790); like the first two, no rule for member writes
        - 8: GF_LENT_MEMBERS (qore#9701): a rule for member writes
        - 16 and up: free

        How a rule for member writes is added here: it takes a flag of its own, stores it in this byte first, and then
        sets \c WG_MORE_RULES in write_gate (never without a flag of such a rule).  A member write tests write_gate
        once, as before, and only in the slow path does it read this byte to find which rules apply; a flag that is no
        rule for member writes does not set \c WG_MORE_RULES.
    */
    std::atomic<uint8_t> gate_flags{0};
    //! gate_flags: code that a sandbox governs attached code to the object by name (an import, a load, a parse or a
    //! commit into a Program) when it was not registered; set once, never cleared, and no registration accepts the
    //! object (qore#9569; see qore_object_mark_governed_attach())
    static constexpr uint8_t AG_GOVERNED_ATTACH = 1;
    //! gate_flags: set with AG_GOVERNED_ATTACH by a change other than a parse or a commit (an import, a module load):
    //! a governed parse or commit also makes the Program a sandboxed one, which host code may register as a handle,
    //! while code attached by name stays in the Program after such a parse, so the test made before a Program is
    //! taken as a handle is of this bit (qore#9569)
    static constexpr uint8_t AG_GOVERNED_ATTACH_BY_NAME = 2;
    //! gate_flags: a registration of code that no sandbox governs accepted the object, a sandboxed Program, as a
    //! handle, which it does not mark as registered: code that a sandbox governs attaches no code to it by name from
    //! then on (qore#9790; see qore_registered_store_governed_attach()); set under the lock of the entry of the pin
    //! table of the object
    static constexpr uint8_t AG_REGISTERED_HANDLE = 4;
    //! gate_flags: code that does not own the object stores no code and no object in its public members that the
    //! member did not hold before (qore#9701); set with setLentMembers(), and in force once \c WG_MORE_RULES is set in
    //! write_gate, when the construction of the object has ended (see activateMemberRules())
    static constexpr uint8_t GF_LENT_MEMBERS = 8;
    //! gate_flags: the flags of the rules for member writes, for which \c WG_MORE_RULES is set in write_gate
    static constexpr uint8_t GF_MEMBER_RULES = GF_LENT_MEMBERS;
    static_assert(AG_GOVERNED_ATTACH + AG_GOVERNED_ATTACH_BY_NAME + AG_REGISTERED_HANDLE + GF_LENT_MEMBERS
        == (AG_GOVERNED_ATTACH | AG_GOVERNED_ATTACH_BY_NAME | AG_REGISTERED_HANDLE | GF_LENT_MEMBERS),
        "the gate_flags bits must not overlap");

    //! Program ID of the unsandboxed functional-domain-restricted Program that created this object, or 0 (qore#9015)
    /** Set once at construction time and never modified thereafter.  An object created by host code, by a sandboxed
        Program, or by a module's Program records 0 (belongs to no restricted caller).  When the writing frame is an
        unsandboxed functional-domain-restricted Program, a shared object stays mutable only by the exact Program whose
        ID matches \c creator_pgm_id.  Program IDs are allocated monotonically and are not reused in normal operation.
    */
    qore_program_id_t creator_pgm_id = 0;

    //! write_gate: the object is shared by every Program of the process; set once, never cleared (qore#6843)
    static constexpr uint8_t WG_SHARED = 1;
    //! write_gate: a data breakpoint watches a member of the object (qore#5565); counted by the registry of the
    //! watched objects in lib/QoreDataBreakpoint.cpp, which sets and clears it
    static constexpr uint8_t WG_WATCHED = 2;
    //! write_gate: the object is a constant of the whole process (a copy of process_constant, qore#6749); set once,
    //! never cleared
    static constexpr uint8_t WG_PROCESS_CONSTANT = 4;
    //! write_gate: a process-wide registration has accepted the object (qore#7882); set once, never cleared
    /** Every registration sets it on every object of its value's graph before the registry publishes the value (see
        qore_check_process_wide_registration_of(): for governed code, the objects are marked after the first walk and
        the value is checked again; a registration of host code marks the graph with no check), and host code that
        adds an object to a registered graph marks it once the change has stored it.  Code that a sandbox governs, also
        trusted (governed) code, then changes the object only with plain data or with objects that are registered too,
        and adds, replaces or drops no object, code or callback otherwise (see checkRegisteredChange()); a refusal
        raises SANDBOX-REGISTRATION-ERROR.  Code that no sandbox governs is not affected.  It does not mark the object as
        shared (WG_SHARED): the shared mark stays the mark that trusted code sets for an object of its own, which
        library code takes as the state of an object that it froze (a data provider type or field), and a graph that
        the host registers can hold an object that governed code created
    */
    static constexpr uint8_t WG_REGISTERED = 8;
    //! write_gate: set with WG_REGISTERED on an object whose contents are still to be read (qore#7882)
    /** The marking walk (QoreRegisteredGraphMarker) sets it with the mark of each object that it finds, before it
        reads what the object holds, and clears it alone once it has marked and read the whole graph, so that an object
        without it ("registered and done") holds only objects that are done too.  It is needed for two cases:
        - another walk that reaches the object while the first one is still running reads it again instead of taking
          it as done, as the first one may still fail;
        - a walk that fails (and so the change that it was made for is not made) leaves the objects that it marked and
          did not read with it (over-marking): the next walk that reaches one of them reads it.
        A change by code that a sandbox governs does not read the object's contents; a value that it stores while
        the bit is set is judged by the data, attach and drop rules only (qore#8153).
    */
    static constexpr uint8_t WG_REGISTERED_PENDING = 16;
    //! write_gate: the object is a logger that a setter of a process-wide async I/O logger published, with the classes
    //! of the logger module, for code that no sandbox governs, and so froze (qore#8245); set once, never cleared
    /** A setter that is given the logger again does not publish it again (see qore_publish_async_io_logger()): what
        the logger reached when it was published stays frozen, as the marks are never cleared, and a logger with the bit
        that a server restores on its cleanup path so cannot fail as busy (a logger that only code that a sandbox
        governs set has no bit, and is published in full by the next set of other code, which can fail as busy).  Not
        a bit of WG_MEMBER_WRITE: member writes do not test it
    */
    static constexpr uint8_t WG_LOGGER_PUBLISHED = 32;
    //! write_gate: trusted code vouched for the members that classes of the object declare (qore#8992)
    /** Set by shareChecked() with \a checked when the code that shares the object runs in a class of the object's
        hierarchy and no sandbox governs it (the class context of the caller of SandboxManager::shareObject(); for the
        C++ API, qore_share_object(), the builtin class whose method calls it): that class is added to the classes
        recorded for the object in the table of the vouched objects (see getVouchedClassIds()), which only such objects
        enter, and the bit is set.  The check of a published value of code that no sandbox governs then does not read
        the members that these classes declare (also their \c private:internal and transient ones; the private data of
        builtin classes is still read) when it reaches the object below the value's root, and reads every other member:
        one that a subclass declares, or one that a base class declares, which the vouching code may have set from a
        value that its caller gave (a logger), is checked, unless that class vouched too.  A write of such a member by
        code that runs in another class drops the vouch of the declaring class (dropVouchesForWrite()); the bit stays,
        and the table then records the classes that still vouch.  The check of governed code ignores it.  Not a
        member-write bit.
    */
    static constexpr uint8_t WG_VOUCHED = 64;
    //! write_gate: more rules apply to the member writes of the object; gate_flags says which (qore#9701)
    /** The last bit of the byte: a later rule for member writes takes a flag in gate_flags, not a bit here.  Set after
        the flag of the rule (release; see activateMemberRules()) and never cleared, so code that reads it with acquire
        ordering finds the flag
    */
    static constexpr uint8_t WG_MORE_RULES = 128;
    //! write_gate: the bits for which a member write leaves its fast path (see hasMemberWriteGate()); a constant of
    //! the whole process is tested where its members are written (setValueIntern(), the lvalue paths)
    static constexpr uint8_t WG_MEMBER_WRITE = WG_SHARED | WG_WATCHED | WG_REGISTERED | WG_REGISTERED_PENDING
        | WG_MORE_RULES;
    //! write_gate: the bits of the object's state as an object for every Program of the process (getShareBits())
    static constexpr uint8_t WG_SHARE_BITS = WG_SHARED | WG_REGISTERED;
    // the bits of the debugger (qore#5565) and of the shared and registered state (qore#6843, qore#6749, qore#7882)
    // share the byte: each is a bit of its own, so that setting or clearing one never changes another (the sum of
    // the bits equals their union only if no two of them overlap)
    static_assert(WG_SHARED + WG_WATCHED + WG_PROCESS_CONSTANT + WG_REGISTERED + WG_REGISTERED_PENDING
        + WG_LOGGER_PUBLISHED + WG_VOUCHED + WG_MORE_RULES
        == (WG_SHARED | WG_WATCHED | WG_PROCESS_CONSTANT | WG_REGISTERED | WG_REGISTERED_PENDING | WG_LOGGER_PUBLISHED
            | WG_VOUCHED | WG_MORE_RULES),
        "the write_gate bits must not overlap");
    static_assert((WG_VOUCHED & (WG_MEMBER_WRITE | WG_SHARE_BITS)) == 0,
        "the vouch bit is no member-write or share bit");
    static_assert((WG_MEMBER_WRITE & (WG_PROCESS_CONSTANT | WG_LOGGER_PUBLISHED)) == 0
        && (WG_SHARE_BITS & ~WG_MEMBER_WRITE) == 0,
        "every share bit takes a member write off its fast path; a process constant is tested where it is written");


    QoreObject* obj;

#ifdef DEBUG
    //! The weak references that the dereferences taking the count to zero may release
    /** The object's base weak reference, plus one for each reference taken when the count was zero (a destructor
        making its object reachable again, or the deletion's own reference when others released the count to zero
        first; see takeCollectDeleteReference()).  Each dereference that takes the count to zero once the object is
        being destroyed releases one of them, and they must never run out: a release beyond them frees the object while
        other weak references (the self reference of a poll operation's private data, for one) still use it.
    */
    std::atomic<int> dbg_zero_count_weak_refs{1};

    //! Accounts for the release of a weak reference owed to a dereference that took the count to zero
    DLLLOCAL void dbgReleaseZeroCountWeakRef() {
        int rv = --dbg_zero_count_weak_refs;
        if (rv < 0) {
            printd(0, "qore_object_private::dbgReleaseZeroCountWeakRef() this: %p '%s': weak reference released "
                "for a dereference to zero that had none\n", this, getName());
            assert(false);
        }
    }
#endif

    //! Unique hash computed lazily on first getUniqueHash() call — stable for
    //! the object's lifetime and globally unique even when malloc reuses
    //! addresses. Deferred to keep the constructor cheap (the SHA1+sprintf
    //! chain consumes stack that can push deep recursion past the stack guard).
    mutable std::atomic<QoreStringNode*> unique_hash{nullptr};


    //! Marks the object as shared by every Program of the process; see write_gate
    DLLLOCAL void setShared() {
        write_gate.fetch_or(WG_SHARED, std::memory_order_release);
    }

    //! Records that the object passed the whole check of a published value of the given kind that started when the
    //! publication generation was \a gen (qore#8992); see pub_checked
    /** A mark of the check of code that a sandbox governs at the same generation is not lowered to that of code that
        none governs; a mark of an older generation is replaced (it is no longer valid anyway)
    */
    DLLLOCAL void setPublicationChecked(bool governed, uint64_t gen) {
        if (gen > QORE_PUB_GEN_MAX) {
            return;
        }
        uint32_t mark = (static_cast<uint32_t>(gen) << 1) | (governed ? 1 : 0);
        uint32_t cur = pub_checked.load(std::memory_order_relaxed);
        while (cur != mark && !(cur == (mark | 1))) {
            if (pub_checked.compare_exchange_weak(cur, mark, std::memory_order_seq_cst, std::memory_order_relaxed)) {
                break;
            }
        }
    }

    //! Returns true if the object passed the whole check of a published value of the given kind, and no change that
    //! a check could miss was made since (qore#8992); see pub_checked
    DLLLOCAL bool isPublicationChecked(bool governed) const {
        uint32_t mark = pub_checked.load(std::memory_order_seq_cst);
        if (!mark) [[likely]] {
            return false;
        }
        return qore_publication_mark_valid(mark, governed);
    }

    //! Called with the object's write lock held after a change of its members was accepted (qore#8992): if the object
    //! is shared, a check of a published value that runs now, or one that the object passed, is made invalid, and a
    //! vouch for the member by another class than the writer's is dropped
    /** @param mem the member written, or nullptr if not known (a merge, a deletion of several members)
        @param get_ctx gives the class context of the code that writes the member (nullptr for none); called only for
        an object that trusted code vouched for
    */
    template <typename F>
    DLLLOCAL void noteSharedChange(const char* mem, F get_ctx) {
        uint8_t g = write_gate.load(std::memory_order_seq_cst);
        if (!(g & WG_SHARED)) [[likely]] {
            return;
        }
        noteSharedChangeIntern(g & WG_VOUCHED ? get_ctx() : nullptr, g, mem);
    }

    //! The slow path of noteSharedChange()
    DLLLOCAL void noteSharedChangeIntern(const qore_class_private* writer_ctx, uint8_t g, const char* mem);

    //! Drops the vouch of each class that declares the member \a mem (of every class if nullptr) but the writer's
    //! (qore#8992); see WG_VOUCHED
    DLLLOCAL void dropVouchesForWrite(const qore_class_private* writer_ctx, const char* mem);

    //! Records that trusted code vouched for the members that the class with the given ID declares (qore#8992); see
    //! WG_VOUCHED
    /** Each class of the object whose code vouches for it is recorded (an object of a class that inherits two classes
        that share it in their constructors is vouched for by both); if the class cannot be recorded (no memory), the
        object is not vouched for by it, and its members are checked (fails closed)
    */
    DLLLOCAL void setVouchedBy(qore_classid_t cid);

    //! Gives the IDs of the classes whose members trusted code vouched for (qore#8992); see WG_VOUCHED
    /** @return false if no class vouched for the object (\a cids is not changed then)
    */
    DLLLOCAL bool getVouchedClassIds(qore_vouched_class_ids_t& cids) const {
        if (!(write_gate.load(std::memory_order_acquire) & WG_VOUCHED)) [[likely]] {
            return false;
        }
        return getVouchedClassIdsIntern(cids);
    }

    //! Returns true if the object is marked as shared by every Program of the process; see write_gate
    DLLLOCAL bool isShared() const {
        return write_gate.load(std::memory_order_relaxed) & WG_SHARED;
    }

    //! Returns true if the writing code is restricted for shared-object checks on this object (qore#9015)
    DLLLOCAL bool isCallerRestrictedForShared() const {
        return qore_caller_is_restricted_for_shared_objects(creator_pgm_id);
    }

    //! Returns true if a member write must take the checked path: the object is shared, watched or registered; see
    //! write_gate
    DLLLOCAL bool hasMemberWriteGate() const {
        return write_gate.load(std::memory_order_relaxed) & WG_MEMBER_WRITE;
    }

    //! Marks the object as registered process-wide; see WG_REGISTERED
    DLLLOCAL void setRegistered() {
        write_gate.fetch_or(WG_REGISTERED, std::memory_order_release);
    }

    //! Marks the object as registered and done if it holds nothing that a marking walk reads: no members and no private
    //! data for which \a reads returns true; decided with its read lock held, taken only if it is free now, so that a
    //! member write made meanwhile is checked as for a registered object (qore#7882)
    /** @return true if the object was marked done, false if it must be read (or its lock is not free now)
    */
    DLLLOCAL bool markRegisteredIfNothingToRead(bool (*reads)(qore_classid_t));

    //! Returns 1 if the object is a handle of a sandboxed Program and holds nothing else (no members), 0 if not, -1 if
    //! another thread holds its lock now and \a wait is false, -2 if the calling thread does; decided with its read
    //! lock held, which is waited for if \a wait is true (a walk that holds no lock, as for any lock that it reads)
    //! and taken only if it is free otherwise, but for an object whose class does not inherit Program, which is none
    //! (0) at once (qore#6948)
    /** A marking walk of a registration of code that no sandbox governs leaves such an object unmarked: the Program is
        an opaque handle, whose entry points check the isolation of the caller, and its contents are not the contents
        of the registry.  The Program records that it was accepted as a handle if it is one (\c registered_handle of
        qore_program_private; qore#9790)

        @return 1 if it is one, 0 if not, 2 if it is one that code that a sandbox governs stored code or an object in,
        which no registration accepts (\a store_desc gets the description of the store), negative if the object is
        busy
    */
    DLLLOCAL int isSandboxedProgramHandle(bool wait = false, std::string* store_desc = nullptr);

    //! Returns the WG_SHARED and WG_REGISTERED bits of the object (qore#7882)
    DLLLOCAL uint8_t getShareBits() const {
        return write_gate.load(std::memory_order_acquire) & WG_SHARE_BITS;
    }

    //! Marks the object as a logger that a setter of a process-wide async I/O logger published; see
    //! WG_LOGGER_PUBLISHED
    DLLLOCAL void setLoggerPublished() {
        write_gate.fetch_or(WG_LOGGER_PUBLISHED, std::memory_order_release);
    }

    //! Returns true if a setter of a process-wide async I/O logger published the object; see WG_LOGGER_PUBLISHED
    DLLLOCAL bool isLoggerPublished() const {
        return write_gate.load(std::memory_order_acquire) & WG_LOGGER_PUBLISHED;
    }

    //! Returns true if a process-wide registration accepted the object; see WG_REGISTERED
    DLLLOCAL bool isRegistered() const {
        return write_gate.load(std::memory_order_acquire) & WG_REGISTERED;
    }

    //! Marks the object as one that governed code attached code to (see AG_GOVERNED_ATTACH; qore#9569); \a by_name:
    //! by a change other than a parse or a commit (see AG_GOVERNED_ATTACH_BY_NAME)
    DLLLOCAL void setGovernedAttach(bool by_name) {
        gate_flags.fetch_or(by_name ? (AG_GOVERNED_ATTACH | AG_GOVERNED_ATTACH_BY_NAME) : AG_GOVERNED_ATTACH,
            std::memory_order_release);
    }

    //! Returns true if governed code attached code to the object by a change other than a parse or a commit (see
    //! AG_GOVERNED_ATTACH_BY_NAME; qore#9569)
    DLLLOCAL bool hasGovernedAttachByName() const {
        return gate_flags.load(std::memory_order_acquire) & AG_GOVERNED_ATTACH_BY_NAME;
    }

    //! Marks the object as a handle that a registration accepted (see AG_REGISTERED_HANDLE; qore#9790)
    DLLLOCAL void setRegisteredHandle() {
        gate_flags.fetch_or(AG_REGISTERED_HANDLE, std::memory_order_release);
    }

    //! Returns true if a registration accepted the object as a handle (see AG_REGISTERED_HANDLE; qore#9790)
    DLLLOCAL bool isRegisteredHandle() const {
        return gate_flags.load(std::memory_order_acquire) & AG_REGISTERED_HANDLE;
    }

    //! Returns true if governed code attached code to the object (see AG_GOVERNED_ATTACH; qore#9569)
    DLLLOCAL bool hasGovernedAttach() const {
        return gate_flags.load(std::memory_order_acquire) & AG_GOVERNED_ATTACH;
    }

    //! Applies the rule of lent objects to the public members once the construction of the object has ended; see
    //! GF_LENT_MEMBERS (qore#9701)
    DLLLOCAL void setLentMembers() {
        gate_flags.fetch_or(GF_LENT_MEMBERS, std::memory_order_release);
    }

    //! Takes the rules for member writes of the object that this object is a copy of (qore#9701)
    DLLLOCAL void copyMemberRules(const qore_object_private& old) {
        uint8_t f = old.gate_flags.load(std::memory_order_acquire) & GF_MEMBER_RULES;
        if (f) [[unlikely]] {
            gate_flags.fetch_or(f, std::memory_order_release);
        }
    }

    //! Called when the construction, the copy or the deserialization of the object has ended: puts the rules for
    //! member writes that it set in force (qore#9701)
    /** Not before: the constructors of the subclasses set public members after the constructor of the class that set
        the rule, and the code that constructs an object for its caller does not own it before it is given to it
    */
    DLLLOCAL int activateMemberRules(ExceptionSink* xsink) {
        if (gate_flags.load(std::memory_order_relaxed) & GF_MEMBER_RULES) [[unlikely]] {
            return activateMemberRulesIntern(xsink);
        }
        return 0;
    }

    //! activateMemberRules() for an object whose code has run to its end or was ended by a Qore exception: it can have
    //! given the object to other code already, which then goes on using it also if the caller does not get it
    /** An exception that \a xsink has does not keep the values of the members from being prepared.  If they cannot be
        prepared, the object is deleted, so that no other code reaches them once its destructor has ended; the caller
        holds a reference to it
    */
    DLLLOCAL int finishMemberRules(ExceptionSink* xsink) {
        if (gate_flags.load(std::memory_order_relaxed) & GF_MEMBER_RULES) [[unlikely]] {
            return finishMemberRulesIntern(xsink);
        }
        return 0;
    }

    //! finishMemberRules() for an object whose construction failed or whose code a C++ exception left
    /** The failure is what the caller reports: what the preparation raises is not kept, unless there is no memory to
        delete it.  \a xsink takes the exceptions of the deletion of an object that could not be prepared
    */
    DLLLOCAL void finishMemberRulesAfterFailure(ExceptionSink* xsink) noexcept {
        if (gate_flags.load(std::memory_order_relaxed) & GF_MEMBER_RULES) [[unlikely]] {
            finishMemberRulesAfterFailureIntern(xsink);
        }
    }

    //! finishMemberRules() for an object that has such a rule
    DLLLOCAL QORE_INTERN_NOINLINE int finishMemberRulesIntern(ExceptionSink* xsink);

    //! finishMemberRulesAfterFailure() for an object that has such a rule
    DLLLOCAL QORE_INTERN_NOINLINE void finishMemberRulesAfterFailureIntern(ExceptionSink* xsink) noexcept;

    //! deletes an object whose members could not be prepared; if there is no memory to call its destructor, the
    //! members are detached without it
    DLLLOCAL void deleteNotPrepared(ExceptionSink* xsink) noexcept;

    //! activateMemberRules() for an object that has such a rule: also prepares the values that its members hold as a
    //! store prepares them (qore_lent_value_prepare()); returns -1 with an exception raised if it cannot
    DLLLOCAL QORE_INTERN_NOINLINE int activateMemberRulesIntern(ExceptionSink* xsink);

    //! Returns true if the rule of lent objects applies to the public members; see GF_LENT_MEMBERS (qore#9701)
    DLLLOCAL bool hasLentMembers() const {
        // the bit first, with acquire ordering: the flag was stored before it
        return (write_gate.load(std::memory_order_acquire) & WG_MORE_RULES)
            && (gate_flags.load(std::memory_order_acquire) & GF_LENT_MEMBERS);
    }

    //! Returns true if the object was given the rule of lent objects, also while it is still constructed (qore#9701)
    DLLLOCAL bool isMarkedLent() const {
        return gate_flags.load(std::memory_order_acquire) & GF_LENT_MEMBERS;
    }

    //! Returns true if member \a mem is public, or not declared, for the class context of the calling code (qore#9701)
    /** Only such members have the rule of lent objects
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool isLentMember(const char* mem) const;

    //! Returns true if the rule of lent objects decides a write of member \a mem by the calling code (qore#9701)
    /** It does if the object has the rule, the member is public (or not declared) and the calling code does not own the
        object (qore_caller_owns_object()); fails closed.  \a mem is nullptr for a change of more than one member
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool lentRuleApplies(const char* mem) const;

    //! Returns true if the calling code does not own the object; fails closed (qore#9701)
    DLLLOCAL bool isLentCaller() const;

    //! Returns true if member \a mem is public, or not declared, for code that runs in the class context \a class_ctx
    DLLLOCAL bool isMemberPublicFor(const char* mem, const qore_class_private* class_ctx) const;

    //! Returns the first member of \a h that the object holds in external storage or that a member write gate writes,
    //! or nullptr
    DLLLOCAL const char* findExternalMergeMember(const QoreHashNode* h) const;

    //! Raises the exception of a change that the rule of lent objects refuses; \a reason: what the change would store
    DLLLOCAL void raiseLentChangeError(const char* what, const char* reason, ExceptionSink* xsink) const;

    //! Marks a registered object as one whose contents are still to be read; see WG_REGISTERED_PENDING
    DLLLOCAL void setRegisteredContentsPending() {
        write_gate.fetch_or(WG_REGISTERED | WG_REGISTERED_PENDING, std::memory_order_release);
    }

    //! Clears WG_REGISTERED_PENDING once what the object holds was read and marked
    DLLLOCAL void clearRegisteredContentsPending() {
        write_gate.fetch_and(static_cast<uint8_t>(~WG_REGISTERED_PENDING), std::memory_order_acq_rel);
    }

    //! Waits until no thread holds the object's write lock, and returns with no lock of it held (qore#7882)
    /** For a marking walk that would have waited for the lock with the lock of another object held: the caller
        releases that lock, waits here, and takes it again
    */
    DLLLOCAL void waitForUnlocked() const {
        QoreSafeVarRWReadLocker sl(const_cast<RSectionLock&>(rml));
    }

    //! Returns true if the member \a key of the object is still held at \a slot and holds \a value (the same node,
    //! or the same scalar); called with the object's lock held (qore#7882)
    DLLLOCAL bool registeredSlotHolds(const char* key, const QoreValue* slot, const QoreValue& value) const;

    //! Returns the member hash of the object (its members, or the members of a class) that holds \a slot as the value
    //! of the member \a key, or nullptr; called with the object's lock held (qore#7882)
    DLLLOCAL const QoreHashNode* registeredSlotHash(const char* key, const QoreValue* slot) const;

    //! Returns the value of the member \a key in the member hash \a h of the object, which is created if it was
    //! removed, or nullptr if \a h is not a member hash of the object (anymore) or an allocation failed (then
    //! \a no_memory is set); called with the object's write lock held, for a plain assignment of the member that
    //! waited with the lock released (qore#7882)
    DLLLOCAL QoreValue* registeredSlotRebind(const char* key, const QoreHashNode* h, bool& no_memory);

    //! Returns true if the object is registered with what it holds still to be read; see WG_REGISTERED_PENDING
    DLLLOCAL bool isRegisteredContentsPending() const {
        return write_gate.load(std::memory_order_acquire) & WG_REGISTERED_PENDING;
    }

    //! Returns 0 if the calling code may make a change of the kind \a kind to the object, which is registered, or
    //! raises SANDBOX-REGISTRATION-ERROR and returns -1 (qore#7882)
    /** See qore_check_registered_object_change(); what host code attaches is marked by the member write that stores it

        @param kind the kind of the change: data (the values must be plain data or registered objects) or attach (the
        values must be registered objects)
        @param values the new values of the change; nullptr if \a count is 0
        @param count the number of values
        @param what what is changed, for the exception (ex: \c "add an appender to")
        @param xsink for the exception
        @param submit true for a submission of work to the object (see registeredCallerDecision())
    */
    DLLLOCAL QORE_INTERN_NOINLINE int checkRegisteredChange(int kind, const QoreValue* values, size_t count,
            const char* what, ExceptionSink* xsink, bool submit = false) const;

    //! Returns the decision of the registered-object rule for the calling code, for a change of a registered object
    /** 0: code that no sandbox governs (allowed), 1: trusted (governed) code (the change is value-checked), -1:
        refused (restricted code, code under an isolation domain, a sandbox that cannot be resolved; fails closed), 2:
        a change made in an update scope for the object by the code that opened it (allowed, as for a shared object)

        @param submit true for a submission of work to the object (ThreadPool::submit()): the shared-object rule then
        allows it in an update scope of the object's own Program (inProgramUpdateScope()), as
        checkSharedSubmitChange() does; the registration rule itself is unchanged (qore#8245)
    */
    DLLLOCAL int registeredCallerDecision(bool submit = false) const;

    //! For a governed check of the object \a o (this object) as a value of a change of another registered object
    //! (\a parent): if its contents are still to be read (WG_REGISTERED_PENDING), reads them with a checked walk that
    //! the governed caller's sandbox limits stop; returns 0 if the object is done then, or raises
    //! SANDBOX-REGISTRATION-ERROR for the change \a what of \a parent with the reason (a cancellation or a limit of
    //! the walk is one) and returns -1 if that walk cannot finish; returns -1 also if the walk raised an exception when
    //! it released what it kept (qore#7882)
    /** Only a value is read so: a registered object that governed code changes is not read for the change, whose
        values and drops the rules of a registered object judge (qore#8153).  Called with no lock held, as the walk
        waits for the locks of the objects that it reads
    */
    DLLLOCAL int completePendingForGoverned(const QoreObject* o, const qore_object_private* parent, const char* what,
            ExceptionSink* xsink) const;


    //! Raises the SANDBOX-REGISTRATION-ERROR of a refused change of the object, which is registered
    DLLLOCAL void raiseRegisteredChangeError(const char* what, const char* reason, ExceptionSink* xsink) const;

    //! Checks the change of a member of the object for an lvalue and sets up the lvalue for a registered object
    /** As checkSharedChange(); for an object that is registered, the lvalue then works on a copy of the member that is
        committed when the value check of its new value passes (trusted, governed, code), or once the whole graph of
        the new value is marked as registered (code that no sandbox governs), when the lvalue ends (qore#7882)
    */
    DLLLOCAL int checkSharedLValueChange(const char* mem, LValueHelper& lvh, ExceptionSink* xsink,
            bool for_remove = false) const {
        if (!(write_gate.load(std::memory_order_relaxed) & WG_MEMBER_WRITE)) [[likely]] {
            return 0;
        }
        return checkSharedLValueChangeIntern(mem, lvh, xsink, for_remove);
    }

    //! Returns 0 if the calling code can merge \a h into the members of the object, which is shared, 1 if it can and
    //! is code that no sandbox governs merging into a registered object (whose merge marks what it adds before it
    //! stores it, see mergeImpl()), or raises an exception and returns -1 (qore#6843, qore#7882)
    DLLLOCAL QORE_INTERN_NOINLINE int checkSharedMergeChange(const QoreHashNode* h, ExceptionSink* xsink) const;

    //! Checks the values of \a h as a governed merge against the members that they replace, with the object's lock
    //! held (qore#7882)
    /** The old value of each member is taken from the storage that the merge writes it to, as mergeInternImpl()
        decides it with \a class_ctx and \a sandbox_write (the internal data of a class for its private:internal
        member).

        With \a lent_sdh, the public members are checked by the rule of lent objects instead
        (qore_lent_changes_check(), qore#9701); \a lent_sdh releases what the check read through weak references,
        after the locks.

        @return 0 if they pass, -1 if not (\a desc says why), -2 if a limit of the caller's sandbox or a cancellation
        stopped the check (its exception was raised in \a xsink)
    */
    DLLLOCAL int registeredMergeValuesCheck(const QoreHashNode* h, std::string& desc, ExceptionSink* xsink,
            const qore_class_private* class_ctx, SandboxWrite sandbox_write,
            SafeDerefHelper* lent_sdh = nullptr) const;
    //! see registeredMergeValuesCheck(); may throw std::bad_alloc
    DLLLOCAL int registeredMergeValuesCheckIntern(const QoreHashNode* h, std::string& desc, ExceptionSink* xsink,
            const qore_class_private* class_ctx, SandboxWrite sandbox_write,
            SafeDerefHelper* lent_sdh) const;

    //! Returns 0 if the calling code can merge the members of another object into the object, 1 if it can and is code
    //! that no sandbox governs merging into a registered object (see mergeImpl()), or raises an exception and returns
    //! -1 (qore#6843, qore#7882)
    DLLLOCAL QORE_INTERN_NOINLINE int checkObjectMergeChange(AutoVLock* vl, ExceptionSink* xsink) const;

    //! checkSharedLValueChange() for an object with a bit of \c WG_MEMBER_WRITE set: a watched write is noted, then
    //! the rules of a registered or shared object decide it; a removal (\a for_remove) from a registered object is
    //! refused to code that a sandbox governs
    DLLLOCAL QORE_INTERN_NOINLINE int checkSharedLValueChangeIntern(const char* mem, LValueHelper& lvh,
            ExceptionSink* xsink, bool for_remove) const;

    //! Binds \a lvh to the member value \a slot of the object, as LValueHelper::setValue(), for the rule that
    //! checkSharedLValueChange() set up (qore#7882), or as LValueHelper::setValue() if there is none for it
    DLLLOCAL QORE_INTERN_NOINLINE void bindMemberLValue(QoreValue& slot, const QoreTypeInfo* mti, LValueHelper& lvh);

    //! Takes the lock of the changes through weak references for a write of a member that is made in place, if the
    //! object is registered; called last, with the object's write lock held (LValueHelper::lockMemberChange())
    DLLLOCAL void lockRegisteredMemberChange(LValueHelper& lvh) const;

    //! the arguments of getSharedMemberLValue() and getSharedMemberLValuePrehashed(), passed by reference so that the
    //! call needs no stack arguments, which the normal path would set up a frame for (qore#7882)
    struct SharedMemberLValueArgs {
        const char* key;
        size_t len;
        size_t hash;
        const qore_class_private* class_ctx;
        const qore_class_private* member_class_ctx;
        const QoreTypeInfo* mti;
        bool for_remove;
        ExceptionSink* xsink;
    };
    //! getLValue() of a member of a shared or registered object, with the object's lock held (qore#7882)
    DLLLOCAL QORE_INTERN_NOINLINE int getSharedMemberLValue(const SharedMemberLValueArgs& a, LValueHelper& lvh);
    //! getLValueResolvedPrehashed() of a member of a shared or registered object, with the object's lock held
    //! (qore#7882)
    DLLLOCAL QORE_INTERN_NOINLINE int getSharedMemberLValuePrehashed(const SharedMemberLValueArgs& a,
            LValueHelper& lvh);
    //! binds \a lvh to the member, with the object's lock held; \a Shared: the object is shared or registered
    template <bool Shared>
    DLLLOCAL int bindMemberLValueImpl(const char* key, size_t len, LValueHelper& lvh,
            const qore_class_private* class_ctx, const qore_class_private* member_class_ctx, const QoreTypeInfo* mti,
            bool for_remove, ExceptionSink* xsink);
    template <bool Shared>
    DLLLOCAL int bindMemberLValuePrehashedImpl(const char* key, size_t hash, LValueHelper& lvh,
            const qore_class_private* member_class_ctx, const QoreTypeInfo* mti, bool for_remove);

    //! Sets or clears the bit of an object whose members a data breakpoint watches (qore#5565)
    /** Called only by the registry of the watched objects (lib/QoreDataBreakpoint.cpp), which counts the watches of
        each object; the bit is atomic, so no lock of the object is taken
    */
    DLLLOCAL void setWatched(bool watched) {
        if (watched) {
            write_gate.fetch_or(WG_WATCHED, std::memory_order_relaxed);
        } else {
            write_gate.fetch_and(static_cast<uint8_t>(~WG_WATCHED), std::memory_order_relaxed);
        }
    }

    //! Returns the value of a member of the object for a data breakpoint of a debugger (qore#5565)
    /** Reads the member in the object's own data with its read lock held; no user code runs (no member gate, no
        accessor)

        @param member the name of the member
        @param deleted set to true if the object has been deleted

        @return the value, referenced, or no value
    */
    DLLLOCAL QoreValue getMemberValueForDataWatch(const char* member, bool& deleted) const;

    //! Checks whether a member of the object can be watched by a data breakpoint of a debugger (qore#5565)
    /** A member that the object holds in its own data can be watched; one held in external storage (an accessor or a
        member gate) or only in the private:internal data of a class cannot

        @return 0 if it can be watched, -1 with \c DATA-BREAKPOINT-ERROR raised if not
    */
    DLLLOCAL int checkMemberForDataWatch(const char* member, ExceptionSink* xsink) const;

    //! Returns true if the calling thread is running the destructor of the object
    DLLLOCAL bool inDestructorOfThisThread() const {
        return status.load(std::memory_order_acquire) == getDestroyingStatus();
    }

    //! Returns the status with which the calling thread marks an object that it destroys: its TID, or
    //! OS_DESTROYING_TID0 for TID 0 (the signal handler thread), which would be OS_OK
    DLLLOCAL static int getDestroyingStatus() {
        int tid = q_gettid();
        assert(tid >= 0);
        return tid ? tid : OS_DESTROYING_TID0;
    }

    //! Returns 0 if the running code can change (or delete) the object, or raises SHARED-OBJECT-ERROR and returns -1
    /** Code that a sandbox governs, or that acts for sandboxed code, cannot change an object that trusted code marked
        as shared, unless the change is made in an update scope for the object (see
        SandboxManager::updateSharedObject()) by the code of the Program that opened it.  The decision depends on the
        running code only, never on a class context that a caller gives (Reflection gives the class that declares a
        member).

        @param mem the member to change, or nullptr if the whole object is deleted or its members are changed together
        @param xsink for the exception
        @param del true if the object is deleted
        @param vl the lock of the lvalue that writes the member, if any: the write of a member of an object that a
        data breakpoint watches is noted for the writing thread now, and recorded for the other Programs when the lock
        is released, after the value is stored (qore#5565)
        @param pending if not null and \a vl is null, set to the record for the other Programs of the write of a
        member of an object that a data breakpoint watches, which the caller makes after the value is stored
        (qore_data_watch_publish_object_write()); with neither, the record is made now
    */
    DLLLOCAL int checkSharedChange(const char* mem, ExceptionSink* xsink, bool del = false, AutoVLock* vl = nullptr,
            DataWatchPendingNote* pending = nullptr) const {
        // one test for all bits: a write of an object that is neither shared, watched nor registered runs the
        // instructions that it ran before (qore#5565, qore#7882)
        if (!(write_gate.load(std::memory_order_relaxed) & WG_MEMBER_WRITE)) [[likely]] {
            return 0;
        }
        return checkSharedChangeIntern(mem, xsink, del, vl, pending);
    }

    //! checkSharedChange() for an object with a bit of \c WG_MEMBER_WRITE set (shared, watched or registered)
    /** A watched object notes the write for the data breakpoints of the debugger (qore#5565), whose record for the
        other Programs is made after the value is stored where the caller allows it, then the rules of a registered or
        shared object decide it (checkSharedRuleIntern())
    */
    DLLLOCAL QORE_INTERN_NOINLINE int checkSharedChangeIntern(const char* mem, ExceptionSink* xsink, bool del,
            AutoVLock* vl, DataWatchPendingNote* pending) const;

    //! checkSharedChange() for the removal of member \a mem; returns 1 for trusted (governed) code that removes a
    //! member of a registered object: the removal is then made only if the member's value holds no object or code
    //! (checkRegisteredMemberRemoval(), called with the object's lock held; qore#7882)
    /** \a vl and \a pending: the record of the removal of a member of a watched object for the other Programs, as for
        checkSharedChange() (qore#5565)
    */
    DLLLOCAL int checkSharedMemberRemoval(const char* mem, ExceptionSink* xsink, AutoVLock* vl = nullptr,
            DataWatchPendingNote* pending = nullptr) const {
        if (!(write_gate.load(std::memory_order_relaxed) & WG_MEMBER_WRITE)) [[likely]] {
            return 0;
        }
        return checkSharedMemberRemovalIntern(mem, xsink, vl, pending);
    }

    //! checkSharedMemberRemoval() for an object with a bit of WG_MEMBER_WRITE set
    DLLLOCAL QORE_INTERN_NOINLINE int checkSharedMemberRemovalIntern(const char* mem, ExceptionSink* xsink,
            AutoVLock* vl, DataWatchPendingNote* pending) const;

    //! notes the write of a member of the object, which a data breakpoint watches, for the writing thread, and records
    //! it for the other Programs with \a vl, through \a pending or now (qore#5565); see checkSharedChange()
    DLLLOCAL QORE_INTERN_NOINLINE void noteWatchedWrite(AutoVLock* vl, DataWatchPendingNote* pending) const;

    //! notes a write of a watched member again for the writing thread once the marking walk of what host code stores
    //! in a registered object ended, before the store (qore#5565, qore#7882)
    /** The walk runs between the first note (noteWatchedWrite()) and the store with no lock held: code that it runs (a
        destructor of a value whose last reference it released, or the hooks of a test) can have a debugger event of
        the writing thread, which compares the noted watches then, before the value is stored, and clears the note.
        The record for the other Programs is made once, from the first note, after the store
    */
    DLLLOCAL void noteWatchedWriteAfterWalk() const {
        if (write_gate.load(std::memory_order_relaxed) & WG_WATCHED) {
            (void)qore_data_watch_note_object_write_pre(obj);
        }
    }

    //! the rules of checkSharedChangeIntern() without the note of a watched object: of a registered object
    //! (qore#7882), then of a shared object (qore#6843); for callers that noted the write already
    DLLLOCAL QORE_INTERN_NOINLINE int checkSharedRuleIntern(const char* mem, ExceptionSink* xsink, bool del) const;

    //! Returns 0 if trusted (governed) code may remove member \a key of a registered object, whose value is \a ov: it
    //! holds no object or code (plain data); raises SANDBOX-REGISTRATION-ERROR and returns -1 if not; called with the
    //! object's lock held (qore#7882)
    DLLLOCAL int checkRegisteredMemberRemoval(const char* key, const QoreValue ov, ExceptionSink* xsink) const;

    //! checkRegisteredMemberRemoval() for the members named by \a l (a slice), all of which must hold plain data;
    //! called with the object's lock held (qore#7882)
    DLLLOCAL int checkRegisteredMembersRemoval(const QoreListNode* l, const qore_class_private* class_ctx,
            SandboxWrite sandbox_write, ExceptionSink* xsink);

    //! Runs \a update with the object writable for the code of the Program that calls it; see
    //! SandboxManager::updateSharedObject()
    /** @return the value that \a update returns, or no value with an exception raised
    */
    DLLLOCAL QoreValue runSharedUpdate(const ResolvedCallReferenceNode* update, ExceptionSink* xsink);

    //! Runs the C++ \a update in an update scope for the code of the object's Program; see
    //! qore_update_shared_object()
    /** @return the value that \a update returns, or no value with an exception raised if the scope cannot be opened
    */
    DLLLOCAL QoreValue runSharedUpdateNative(q_shared_object_update_t update, void* arg, ExceptionSink* xsink);

    //! Returns 0 if an update scope can be opened for the object for the code of \a scope_pgm, or raises
    //! SHARED-OBJECT-ERROR and returns -1
    /** The checks of runSharedUpdate() and runSharedUpdateNative() that do not concern a closure: the object is
        shared, \a scope_pgm is a Program that no sandbox governs, and the calling code is not code that sandboxed code
        called in an open update scope

        @param scope_pgm the Program whose code changes the object in the scope, or nullptr if there is none
        @param native true for runSharedUpdateNative(), for the message of the exception
        @param xsink for the exception
    */
    DLLLOCAL int checkOpenSharedUpdateScope(const QoreProgram* scope_pgm, bool native, ExceptionSink* xsink) const;

    //! Returns 0 if \a callback may run on behalf of the calling code while the object is changed, or raises
    //! SHARED-OBJECT-ERROR and returns -1; see SandboxManager::checkSharedObjectCallback()
    DLLLOCAL int checkSharedCallback(const ResolvedCallReferenceNode* callback, const char* what,
            ExceptionSink* xsink) const;

    //! Returns 0 if the calling code can change the object in a method, or raises SHARED-OBJECT-ERROR and returns -1
    /** For SandboxManager::checkSharedObjectChange(): code that a sandbox governs cannot change a shared object, also
        through the methods of its class

        @param what what is changed, for the exception
        @param xsink for the exception
    */
    DLLLOCAL int checkSharedMethodChange(const char* what, ExceptionSink* xsink) const;

    //! Returns 0 if the calling code can change the object in a method, or raises SHARED-OBJECT-ERROR and returns -1
    /** For qore_check_shared_object_update(): decides as checkSharedMethodChange(), except that a change in an update
        scope for the object by the code of the Program that opened it is allowed, as a member write there is
        (inOwnUpdateScope())

        @param what what is changed, phrased for an object (ex: \c "process an event of"), for the exception
        @param xsink for the exception
    */
    DLLLOCAL int checkSharedUpdateChange(const char* what, ExceptionSink* xsink) const;

    //! Returns true if the calling code runs in an update scope for the object, as the code of the Program that opened
    //! it or of a class that the object inherits, and no code that a sandbox governs was entered since the scope opened
    /** The class of the object can be declared in another Program than the class that it is derived from, which can be
        a module's: the code of the inherited class runs in the Program of the module (runsInheritedClassCode();
        qore#9880)

        @param governed true: also no code of a trusted (governed) sandbox was entered since; false: only no code of a
        restricting sandbox (as qore_thread_sandboxed_entered_since())
    */
    DLLLOCAL bool inOwnUpdateScope(bool governed) const;

    //! Returns true if the calling code is a method of a class of the object that runs for the object itself, in the
    //! Program \a run_pgm that declared the class, which no sandbox restricts (qore#9880)
    /** Fails closed: false for code that runs outside a class or for another object, for a class that restricted code
        declared, and for a class whose Program is gone
    */
    DLLLOCAL bool runsInheritedClassCode(const QoreProgram* run_pgm) const;

    //! Returns true if the calling code runs in an update scope opened by the object's Program (for any object), as
    //! that Program's code, and no restricted code was entered since the scope opened, also code that has returned
    /** For ThreadPool::submit() (qore#8245): a host object that an update scope changes, such as a logger appender
        that a tenant's event is given to, may hand work to an object of its own Program that the same publication
        froze, such as its thread pool.  Only the innermost scope is looked at.  Restricted code entered since the
        scope opened ends it for good (qore_thread_restricted_entered_since()), as does restricted code that runs now
        (qore_thread_sandboxed_entered_since()).  The rule holds per scope: the logger opens a scope of its own for
        each phase of an event (filters, serialization, layout, event processing), and restricted code that ran and
        returned in an earlier scope ends no later one, which it can affect only through the data that it returned.
        Any object of the Program may be submitted to, not only one that the scope's object reaches.  A call that
        records a sandboxed caller in the scope (a module load or a Program call of the scope's code, which see the
        restricted caller below the scope) counts as an entry of restricted code, which fails closed
    */
    DLLLOCAL bool inProgramUpdateScope() const;

    //! Returns 0 if the calling code can submit work to the object, or raises SHARED-OBJECT-ERROR and returns -1
    /** As checkSharedMethodChange(), except that the call is allowed in an update scope of the object's own Program
        (inProgramUpdateScope(); qore#8245)
    */
    DLLLOCAL int checkSharedSubmitChange(const char* what, ExceptionSink* xsink) const;

    //! Returns 0 if the calling code can change the object as its owner, or raises SHARED-OBJECT-ERROR and returns -1
    /** For SandboxManager::checkObjectOwnedByCaller(), which checks it before the owner rule (qore#6842): decides as
        checkSharedMethodChange() does, for a \a what phrased for an object (ex: \c "change the logger of")

        @param what what the caller tried to do, for the exception
        @param xsink for the exception
    */
    DLLLOCAL int checkSharedOwnerChange(const char* what, ExceptionSink* xsink) const;

    //! Returns 0 if the calling code can copy the object with the copy method of \a copy_cls, or raises
    //! SHARED-OBJECT-ERROR and returns -1 (qore#7667)
    /** Called only for an object marked as shared, before the copy is made.  It decides as checkSharedMethodChange()
        does (code that is sandboxed or acts for sandboxed code; fails closed), with no update-scope exemption: such
        code can copy a shared object only if \a copy_cls or one of its base classes declares copy() in Qore code
        (qore_class_private::hasUserCopyMethod()), as the copy is an ordinary object with copies of all members, also
        of the private members that the classes of the object protect with SandboxManager::isSharedObject(), and a
        copy method is where a class resets them.  Such code is also refused a copy with the copy method of another
        class than the object's (Reflection's CopyMethod of a base class), which would not run the copy methods of
        the object's subclasses.  The copy is never marked as shared here.

        @param copy_cls the class whose copy runs
        @param xsink for the exception
    */
    DLLLOCAL QORE_INTERN_NOINLINE int checkSharedCopy(const qore_class_private& copy_cls, ExceptionSink* xsink) const;

    //! Returns 0 if the calling code can serialize the object, or raises SHARED-OBJECT-ERROR and returns -1
    //! (qore#7673)
    /** Called only for an object marked as shared, before it is serialized.  It decides as checkSharedCopy() does
        (code that is sandboxed or acts for sandboxed code; fails closed; no update-scope exemption): such code cannot
        serialize a shared object, as the data would give it all of the object's members, also the private ones.

        @param xsink for the exception
        @param chain_sandboxed true if sandboxed code is in the chain of callers, as the serialization decided it
        once (QoreSerializationCaller::chainSandboxed())
    */
    DLLLOCAL QORE_INTERN_NOINLINE int checkSharedSerialize(ExceptionSink* xsink, bool chain_sandboxed) const;

    //! Marks the object as shared if the calling code may share objects, or raises SHARED-OBJECT-ERROR and returns -1
    /** see qore_caller_may_share_objects() and SandboxManager::shareObject()

        @param xsink for the exception
        @param checked true if the calling (trusted) code vouches for the members that its class declares: if
        \a vouching_cls is a class of the object's hierarchy, the object is recorded as vouched for by that class for
        the publications of code that no sandbox governs (WG_VOUCHED, never a publication-checked bit); false for code
        that shares the object only so that a check that follows can walk it (qore#8992)
        @param vouching_cls the class of the code that shares the object (the class context of its caller), or
        nullptr if it runs in no class, which vouches for no member
    */
    DLLLOCAL int shareChecked(ExceptionSink* xsink, bool checked, const qore_class_private* vouching_cls);

    DLLLOCAL qore_object_private(QoreObject* n_obj, const QoreClass *oc, QoreProgram* p, QoreHashNode* n_data,
            const QoreTypeInfo* n_instantiated_type = nullptr);

    DLLLOCAL ~qore_object_private();

    DLLLOCAL void incScanPrivateData();
    DLLLOCAL void decScanPrivateData();

    //! Registers private data for AbstractScannablePrivateData::scanValues(); see QoreObject::addPrivateDataScan()
    DLLLOCAL void addPrivateDataScan(qore_classid_t key);
    //! Undoes one registration of addPrivateDataScan(); see QoreObject::removePrivateDataScan()
    DLLLOCAL void removePrivateDataScan(qore_classid_t key);

    DLLLOCAL void plusEquals(const AbstractQoreNode* v, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink) {
        if (!v) {
            return;
        }

        // do not need ensure_unique() for objects
        if (v->getType() == NT_OBJECT) {
            merge(*const_cast<QoreObject*>(reinterpret_cast<const QoreObject*>(v))->priv, vl, sdh, xsink);
        } else if (v->getType() == NT_HASH) {
            merge(reinterpret_cast<const QoreHashNode*>(v), vl, sdh, xsink);
        }
    }

    DLLLOCAL void plusEquals(const AbstractQoreNode* v, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy) {
        if (!v) {
            return;
        }
        if (v->getType() == NT_OBJECT) {
            merge(*const_cast<QoreObject*>(static_cast<const QoreObject*>(v))->priv, vl, sdh, xsink, policy);
        } else if (v->getType() == NT_HASH) {
            merge(static_cast<const QoreHashNode*>(v), vl, sdh, xsink, policy);
        }
    }

    DLLLOCAL void merge(qore_object_private& o, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink);

    DLLLOCAL void merge(qore_object_private& o, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy);

    template <bool Lexical>
    DLLLOCAL void mergeImpl(qore_object_private& o, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy, uint8_t checked_state, bool walk = false);

    DLLLOCAL void merge(const QoreHashNode* h, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy);

    //! merges \a h into the members; \a prepared_state: the rules that prepareMergeOperand() prepared \a h for
    template <bool Lexical>
    DLLLOCAL void mergeImpl(const QoreHashNode* h, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy, uint8_t checked_state, bool walk = false, uint8_t prepared_state = 0);

    //! Replaces the hash \a h that is merged into a registered or lent object with one that no other code can change
    /** Called before anything reads \a h: the merge checks its values and then stores them, and another thread could
        change a list or a hash in it through a weak reference in between.  The values are prepared as the stores of
        single members prepare theirs (qore_weak_target_detach(), qore#8936; qore_lent_value_prepare(), qore#9701).
        A list or a hash that no weak reference designates here is copied by a later weak assignment, as the caller
        holds it too, so that it is used as it is

        @param h the hash; replaced if a value of it was, and then released by \a sdh
        @return 0 if OK, -1 if an exception was raised; nothing was merged
    */
    DLLLOCAL QORE_INTERN_NOINLINE int prepareMergeOperand(const QoreHashNode*& h, SafeDerefHelper& sdh,
            ExceptionSink* xsink) const;

    //! Returns 0 if a change that was decided for an object that was not shared then can be made now that the
    //! object's lock is held, 1 if it can and is a change of code that no sandbox governs of an object that a
    //! process-wide registration accepted meanwhile (what it adds is then marked), or raises an exception and returns
    //! -1 (qore#7882)
    /** The object can have been shared or registered after the check made before its lock was taken: the change of
        code that a sandbox governs is then refused (fails closed); the registration's second walk, which takes the
        lock, sees the change of other code
    */
    DLLLOCAL QORE_INTERN_NOINLINE int checkSharedSinceUnlocked(const char* what, ExceptionSink* xsink) const;

    DLLLOCAL int mergeAccessorMembers(const QoreHashNode* ext, const qore_class_private* class_ctx,
        AutoVLock& vl, ExceptionSink* xsink,
            LexicalSemanticPolicy policy);

    template <bool Lexical>
    DLLLOCAL int mergeAccessorMembersImpl(const QoreHashNode* ext, const qore_class_private* class_ctx,
        AutoVLock& vl, ExceptionSink* xsink,
            LexicalSemanticPolicy policy);

    DLLLOCAL void mergeIntern(ExceptionSink* xsink, const QoreHashNode* h, bool& check_recursive,
        const qore_class_private* class_ctx, SafeDerefHelper& sdh, const QoreHashNode* new_internal_data,
            LexicalSemanticPolicy policy);

    //! merges \a h and \a new_internal_data with the object's lock held
    /** @param sandbox_write how the writes of non-public members are checked against the sandboxed write rule
        (qore#6842): the result of sandboxedWriterDenied() that the caller decided before it took the lock
        @param bound the reference elements of the values of \a h bound before the lock was taken
        (mergeBindReferences()), or nullptr: a value of a member whose type can bind a reference is checked with a
        probe, and a reference element that is not in \a bound fails the merge closed with REFERENCE-BIND-ERROR, as it
        is not bound under the lock (qore#7391)
        @param prepared_state the rules (WG_REGISTERED, WG_MORE_RULES) that the values of \a h were prepared for
        (prepareMergeOperand()): the values that were checked are stored, not copies made after the check (qore#9701)
    */
    template <bool Lexical>
    DLLLOCAL void mergeInternImpl(ExceptionSink* xsink, const QoreHashNode* h, bool& check_recursive,
        const qore_class_private* class_ctx, SafeDerefHelper& sdh, const QoreHashNode* new_internal_data,
            LexicalSemanticPolicy policy, SandboxWrite sandbox_write, const QoreReferenceBindPairList* bound = nullptr,
            uint8_t prepared_state = 0);

    //! converts the values of \a h whose check for their member would read an iterator (qore#9672)
    /** Called with no lock held, before the object's lock is taken: the methods of an iterator run Qore code, which can
        use the object or wait for a thread that waits for it.  A weak list or hash is converted if a value of the
        member's type can hold an iterator at all, without a look inside: an error is raised before any value is stored
        then.  A value that the merge refuses anyway is left alone: the merge raises the error.

        @param h the values merged: set to \a converted if a value was converted
        @param converted set to a copy of \a h that has the converted values, if there are any

        @return -1 if an exception was raised, 0 if not
    */
    template <bool Lexical>
    DLLLOCAL QORE_INTERN_NOINLINE int mergeConvertIterators(const QoreHashNode*& h,
            ReferenceHolder<QoreHashNode>& converted, const qore_class_private* class_ctx, ExceptionSink* xsink,
            LexicalSemanticPolicy policy);

    //! binds the reference elements of the values of \a h that the members merged into the object bind (qore#7391)
    /** Called before the object's lock is taken: each value of a member whose type can bind a reference is checked
        as the merge checks it, with a probe that records the references instead of binding them, and they are bound
        then, with no lvalue lock held, and added to \a bound.  If \a vl holds a lock, nothing is bound and the merge
        fails closed with REFERENCE-BIND-ERROR (a merge whose lvalue holds a lock and that can bind a reference is
        made by the += operator after it has released it; see mergeMayBindReference()).  An exception that the check
        raises is not reported here: the merge raises it.

        @return -1 if an exception was raised, 0 if not
    */
    template <bool Lexical>
    DLLLOCAL int mergeBindReferences(const QoreHashNode* h, const qore_class_private* class_ctx, const AutoVLock& vl,
            QoreReferenceBindPairList& bound, ExceptionSink* xsink, LexicalSemanticPolicy policy);

    //! returns true if a merge of \a src (a hash or an object) into the object can bind a reference (qore#7391)
    /** True if a member of the object that a key of \a src names has a type that can bind a reference; the += operator
        then merges after the lvalue that holds the object has released its lock
    */
    DLLLOCAL bool mergeMayBindReference(const QoreValue& src) const;

    //! merges the members of the object that the current class context can use into \a hash
    DLLLOCAL void mergeDataToHash(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy) const;

    //! merges the members of the object that the current class context can use into \a hash when this thread holds
    //! the object's lock for writing already (the lvalue of the merge is a member of this object; qore#7107)
    DLLLOCAL void mergeDataToHashHeld(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy) const;

    template <bool Lexical, bool Lock>
    DLLLOCAL void mergeDataToHashImpl(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy) const;

    template <bool Lexical>
    DLLLOCAL void mergeDataToHashIntern(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink,
            LexicalSemanticPolicy policy, const qore_class_private* class_ctx,
            const qore_class_private* storage_ctx) const;

    //! a declared member that a class context with no private access to the object's class uses on the object, and the
    //! storage that holds its value (qore#7180)
    struct ContextStorageMember {
        const char* key;
        const QoreHashNode* store;
    };

    //! returns the declared members that a class context with no private access to the object's class uses on the
    //! object, in the order in which they were declared, with the storage of their values; the object's lock must be held
    /** A class that is on the path of a private:internal inheritance to a member (the class that declares it, and the
        classes between it and the class that inherits it with private:internal) uses the member on the objects of the
        subclasses of that class, as through self, and the member's value is in the storage that the class context has
        for it, which is not the object's data hash (issue #6800): the enumerations of the members list it as the
        access of the member finds it.  The keys are valid as long as the object's class lives; the storages while the
        object's lock is held.

        The members are found in the internal data of the object, so an object with none has no such member, and
        nothing is done for a class context that is not in the object's hierarchy.
    */
    DLLLOCAL void getContextStorageMembers(const qore_class_private* storage_ctx,
            std::vector<ContextStorageMember>& out) const;

    DLLLOCAL void merge(const QoreHashNode* h, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink);

    DLLLOCAL void mergeIntern(ExceptionSink* xsink, const QoreHashNode* h, bool& check_recursive,
        const qore_class_private* class_ctx, SafeDerefHelper& sdh, const QoreHashNode* new_internal_data = nullptr);

    //! moves the values of declared members held in external storage from a hash to be merged into \a ext
    /** @param h the hash to merge, which is modified only if it has such members; the caller owns it
        @param ext receives a hash of the values for such members, if there are any
    */
    DLLLOCAL void takeAccessorMembersForMerge(QoreHashNode* h, ReferenceHolder<QoreHashNode>& ext) const;

    //! writes the values of declared members held in external storage that are merged into the object
    /** called without any lock on the object; the lvalue lock in \a vl is released first, since the setters can
        run any code; access and the declared types are checked as for an assignment

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int mergeAccessorMembers(const QoreHashNode* ext, const qore_class_private* class_ctx, AutoVLock& vl,
        ExceptionSink* xsink);

    DLLLOCAL QoreHashNode* copyData(ExceptionSink* xsink, bool throw_exception = true) const;

    DLLLOCAL int getLValue(const char* key, LValueHelper& lvh, const qore_class_private* class_ctx, bool for_remove,
            ExceptionSink* xsink);

    //! As getLValue(), for a member of self: the object of the method or closure whose code writes it
    /** \a class_ctx is the class of that code; the sandboxed write rule allows the write (see
        checkMemberAccessGetTypeInfo()), so it is not looked at (qore#6842)
    */
    DLLLOCAL int getSelfLValue(const char* key, LValueHelper& lvh, const qore_class_private* class_ctx,
            bool for_remove, ExceptionSink* xsink);

    //! the implementation of getLValue() and getSelfLValue()
    template <bool SelfWrite>
    DLLLOCAL int getLValueImpl(const char* key, LValueHelper& lvh, const qore_class_private* class_ctx,
            bool for_remove, ExceptionSink* xsink);

    //! Raises \c SYSTEM-OBJECT-ERROR and returns -1 if the member write is refused (qore#6749)
    /** see checkProcessConstantWrite() and checkForeignBuiltinMemberWrite(); called only where a member is created
        (the miss path of a member write) and for merges, so that a write to a member that exists, such as a declared
        member, costs nothing more

        @param mem the member written, or nullptr for a merge
        @param h the members merged, or nullptr for a member write
        @param class_ctx the class context of the write
    */
    DLLLOCAL int checkMemberWrite(const char* mem, const QoreHashNode* h, const qore_class_private* class_ctx,
            ExceptionSink* xsink) const {
        // only a constant of the whole process or an object of a builtin class
        if (!process_constant && !qore_class_private::get(*theclass)->sys) [[likely]] {
            return 0;
        }
        return checkProcessConstantWrite(mem, xsink) || checkForeignBuiltinMemberWrite(mem, h, class_ctx, xsink)
            ? -1 : 0;
    }

    //! Raises \c SYSTEM-OBJECT-ERROR and returns -1 if the object is a constant of the whole process (qore#6749)
    /** @param mem the member written, or nullptr for a merge
    */
    DLLLOCAL int checkProcessConstantWrite(const char* mem, ExceptionSink* xsink) const {
        if (!process_constant) [[likely]] {
            return 0;
        }
        return raiseProcessConstantWrite(mem, xsink);
    }

    //! Raises \c SYSTEM-OBJECT-ERROR for a member write to a constant of the whole process; returns -1
    DLLLOCAL int raiseProcessConstantWrite(const char* mem, ExceptionSink* xsink) const;

    //! Raises \c SYSTEM-OBJECT-ERROR and returns -1 if sandboxed code gives a member to a foreign builtin object
    /** The code of a sandboxed Program cannot give an object of a builtin class without a public member list,
        which another Program or the library created, a member that the class does not declare (qore#6749): the
        object can be shared, as one that a module keeps in a static member is, and the member would be read by other
        callers, also by the code of other sandboxes.  The members that the class declares (the private and internal
        members of a builtin class, which its C++ code writes) and the objects that the Program created are not
        affected.

        @param mem the member written, or nullptr for a merge
        @param h the members merged, or nullptr for a member write
        @param class_ctx the class context of the write
    */
    DLLLOCAL int checkForeignBuiltinMemberWrite(const char* mem, const QoreHashNode* h,
            const qore_class_private* class_ctx, ExceptionSink* xsink) const;

    DLLLOCAL QoreStringNode* firstKey(ExceptionSink* xsink) {
        // get the current class context; the public members only if the sandboxed read rule refuses the code the
        // non-public members of the object (qore#7033)
        const qore_class_private* class_ctx = getWholeObjectReadContext(runtime_get_class());
        if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx))
            class_ctx = nullptr;

        QoreAutoVarRWReadLocker al(rml);

        if (status == OS_DELETED) {
            qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
            return nullptr;
        }

        // all the members only in the object's class: another class context sees the members that it can use (issue
        // #6760); not if sandboxed code declared the class and it inherits private members of a class that trusted
        // code declared, which it cannot use (qore#6843)
        if (class_ctx == qore_class_private::get(*theclass) && !class_ctx->sandbox_private_members) {
            const char* str = data->getFirstKey();
            //printd(5, "qore_object_private::firstKey() got %p (%s)\n", str, str ? str : "<null>");
            return !str ? nullptr : new QoreStringNode(str);
        }

        // get first accessible non-internal member
        ConstHashIterator hi(data);
        while (hi.next()) {
            //printd(5, "qore_object_private::firstKey() checking '%s'\n", hi.getKey());
            const qore_class_private* member_class_ctx = nullptr;
            if (!checkMemberAccessIntern(hi.getKey(), false, class_ctx, member_class_ctx))
                return new QoreStringNode(hi.getKey());
            //printd(5, "qore_object_private::firstKey() skipping '%s' (private)\n", hi.getKey());
        }

        return nullptr;
    }

    DLLLOCAL QoreStringNode* lastKey(ExceptionSink* xsink) {
        // get the current class context; the public members only if the sandboxed read rule refuses the code the
        // non-public members of the object (qore#7033)
        const qore_class_private* class_ctx = getWholeObjectReadContext(runtime_get_class());
        if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx))
            class_ctx = nullptr;

        QoreAutoVarRWReadLocker al(rml);

        if (status == OS_DELETED) {
            qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
            return nullptr;
        }

        // all the members only in the object's class (issue #6760), as in firstKey() (qore#6843)
        if (class_ctx == qore_class_private::get(*theclass) && !class_ctx->sandbox_private_members) {
            const char* str = data->getLastKey();
            return !str ? nullptr : new QoreStringNode(str);
        }

        // get last accessible non-internal member
        ReverseConstHashIterator hi(data);
        while (hi.next()) {
            const qore_class_private* member_class_ctx = nullptr;
            if (!checkMemberAccessIntern(hi.getKey(), false, class_ctx, member_class_ctx))
                return new QoreStringNode(hi.getKey());
        }

        return nullptr;
    }

    DLLLOCAL QoreHashNode* getSlice(const QoreListNode* l, ExceptionSink* xsink) const;

    DLLLOCAL int checkMemberAccessIntern(const char* mem, bool has_public_members,
            const qore_class_private* class_ctx, const qore_class_private*& member_class_ctx) const {
        assert(!member_class_ctx);

        const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
        const QoreMemberInfo* info = theclass_priv->runtimeGetMemberInfo(mem, class_ctx);
        if (!info) {
            return has_public_members ? QOA_PUB_ERROR : QOA_OK;
        }
        member_class_ctx = info->getClassContext(class_ctx);
        return theclass_priv->runtimeCheckMemberAccess(info, class_ctx) ? QOA_OK : QOA_PRIV_ERROR;
    }

    //! raises OBJECT-ALREADY-DELETED and returns true if the object is deleted
    /** takes the object's read lock unless \a vl holds the object's lock: the lvalue is then a member of the object
        itself, whose lock this thread holds for writing
    */
    DLLLOCAL bool raiseIfDeleted(const AutoVLock& vl, ExceptionSink* xsink) const {
        QoreSafeVarRWReadLocker sl(rml, qore_auto_vlock_ops(&vl).getRWL() != &rml);
        if (status == OS_DELETED) {
            qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
            return true;
        }
        return false;
    }

    // must be called in the object read lock
    DLLLOCAL const QoreHashNode* getInternalData(const qore_class_private* class_ctx) const {
        return internal_data ? internal_data->find(class_ctx->classID) : nullptr;
    }

    // must be called in the object read lock
    DLLLOCAL QoreHashNode* getInternalData(const qore_class_private* class_ctx) {
        return internal_data ? internal_data->find(class_ctx->classID) : nullptr;
    }

    // must be called in the object write lock
    DLLLOCAL QoreHashNode* getCreateInternalData(const qore_class_private* class_ctx);

    // perform a shallow copy of all object data when executing a copy method
    /** @return -1 for error, 0 for OK
    */
    DLLLOCAL int copyData(ExceptionSink* xsink, const qore_object_private& old);

    DLLLOCAL void setValue(const char* key, QoreValue val, ExceptionSink* xsink);

    DLLLOCAL void setValueIntern(const qore_class_private* class_ctx, const char* key, QoreValue val,
            ExceptionSink* xsink);

    //! the store of setValueIntern(), inline in both of its paths
    /** @param registered the decision for a registered object made before the object's lock (qore#7882): 1 = the
        change is checked with the lock held, 0 = the graph of the value is marked before the lock, -1 = no registered
        rule applies (decided again with the lock held)
        @param lent true if the rule of lent objects decides the change: checked with the lock held (qore#9701)
    */
    DLLLOCAL void setValueStoreIntern(const qore_class_private* class_ctx, const char* key, QoreValue val,
            int registered, bool lent, ExceptionSink* xsink);

    //! the removal of takeMemberImpl() once the member is checked, inline in each of its paths
    /** @param removal 1 if trusted (governed) code removes a member of a registered object, whose value must then be
        plain data (see checkSharedMemberRemoval(); qore#7882), else 0
    */
    DLLLOCAL QoreValue takeMemberStoreIntern(ExceptionSink* xsink, const char* key, bool keep_system_object,
            bool for_delete, bool* exists, const qore_class_private* cls, const qore_class_private* member_class_ctx,
            bool declared, int removal);

    DLLLOCAL int checkMemberAccess(const char* mem, const qore_class_private* class_ctx,
            const qore_class_private*& member_class_ctx) const;

    //! as checkMemberAccess() for the member name \a mem of \a len bytes (qore#7194)
    DLLLOCAL int checkMemberAccess(const char* mem, size_t len, const qore_class_private* class_ctx,
            const qore_class_private*& member_class_ctx) const;

    //! returns the value of the member \a mem of \a len bytes as QoreObject::evalMember() (qore#7194)
    DLLLOCAL QoreValue evalMember(const char* mem, size_t len, ExceptionSink* xsink);

    //! returns true if evalMember() reads the member \a mem without running Qore code: the class has no
    //! memberGate() or the member is accessible in the current class context and the object holds it, and the
    //! member has no accessors (qore#7351)
    /** As evalMember() decides; the object's data is read under its lock
    */
    DLLLOCAL bool memberReadRunsNoCode(const char* mem) const;

    //! Reads a unique container from an ordinary stored member under the object lock (qore#7301).
    DLLLOCAL bool tryReadUniqueWeakMember(const std::string& name, QoreValue& result);

    //! returns the value of the member \a mem of \a obj as QoreObject::evalMember() (qore#7194)
    /** Not inline, so that a call from the IR interpreter's dispatch loop is as small as a call of
        QoreObject::evalMember(); \a mem is a key without a NUL character (made from a C string)
    */
    DLLLOCAL static QORE_INTERN_NOINLINE QoreValue evalMember(QoreObject* obj, const std::string& mem,
            ExceptionSink* xsink);

    DLLLOCAL int checkMemberAccess(const char* mem, const qore_class_private* class_ctx,
            const qore_class_private*& member_class_ctx, ExceptionSink* xsink) const {
        int rc = checkMemberAccess(mem, class_ctx, member_class_ctx);
        if (!rc) {
            return 0;
        }

        if (rc == QOA_PRIV_ERROR) {
            doPrivateException(mem, xsink);
        } else {
            doPublicException(mem, xsink);
        }
        return -1;
    }

    //! Checks the access of a write to a member and returns its type
    /** Used only for writes: a write of a non-public member by the code of a class that sandboxed code declared is
        checked against the sandboxed write rule as well (qore#6842), as \a SW gives; a template that is not inlined (as
        the function was before the rule), so that the write of a member of self (SW_SELF) has the code that it had
        before the rule

        @tparam SW how the write is checked against the sandboxed write rule; a caller that holds the object's lock
        passes the result of sandboxedWriterDenied() (SW_ALLOWED or SW_DENIED), which it decided before it took the
        lock, as the rule looks up the sandboxes of the thread

        @param len the length of the member name \a mem in bytes (qore#7194)
        @param declared if not null, set to true if the member is declared by the class, false if not (a member that
        can be added to and removed from the object)
    */
    template <SandboxWrite SW>
    DLLLOCAL QORE_INTERN_NOINLINE int checkMemberAccessGetTypeInfoT(ExceptionSink* xsink, const char* mem, size_t len,
            const qore_class_private* class_ctx, const qore_class_private*& member_class_ctx,
            const QoreTypeInfo*& typeInfo, bool* declared) const {
        assert(!member_class_ctx);
        const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
        const QoreMemberInfo* mi = theclass_priv->runtimeGetMemberInfo(mem, len, class_ctx);
        if (declared) {
            *declared = mi != nullptr;
        }
        if (mi) {
            if (!theclass_priv->runtimeCheckMemberAccess(mi, class_ctx)) {
                doPrivateException(mem, xsink);
                return -1;
            }
            // the access check above refuses a non-public member without a class context
            if (mi->access > Public && class_ctx) {
                if constexpr (SW == SW_CHECK) {
                    // a load and a branch while no code in the process is sandboxed
                    if (qore_owner_rules_active(class_ctx)
                            && checkSandboxedMemberWrite(mem, class_ctx, xsink)) {
                        return -1;
                    }
                } else if constexpr (SW == SW_DENIED) {
                    raiseSandboxedMemberWriteError(mem, class_ctx, xsink);
                    return -1;
                }
            }

            member_class_ctx = mi->getClassContext(class_ctx);
            // the type of the declaration whose storage the access uses (issue #6670)
            typeInfo = qore_substitute_type_params_if_needed(mi->getStorageTypeInfo(mem, member_class_ctx),
                instantiated_type ? instantiated_type.get() : theclass->getTypeInfo());
            return 0;
        }

        // member is not declared
        if (theclass->hasPublicMembersInHierarchy()) {
            doPublicException(mem, xsink);
            return -1;
        }
        return 0;
    }

    //! Checks the access of a write to a member and returns its type, with the sandboxed write rule (SW_CHECK)
    /** @param declared if not null, set to true if the member is declared by the class, false if not (a member that
        can be added to and removed from the object)
    */
    DLLLOCAL int checkMemberAccessGetTypeInfo(ExceptionSink* xsink, const char* mem,
            const qore_class_private* class_ctx, const qore_class_private*& member_class_ctx,
            const QoreTypeInfo*& typeInfo, bool* declared = nullptr) const {
        return checkMemberAccessGetTypeInfoT<SW_CHECK>(xsink, mem, strlen(mem), class_ctx, member_class_ctx, typeInfo,
            declared);
    }

    //! as above for the member name \a mem of \a len bytes (qore#7194)
    DLLLOCAL int checkMemberAccessGetTypeInfo(ExceptionSink* xsink, const char* mem, size_t len,
            const qore_class_private* class_ctx, const qore_class_private*& member_class_ctx,
            const QoreTypeInfo*& typeInfo, bool* declared = nullptr) const {
        return checkMemberAccessGetTypeInfoT<SW_CHECK>(xsink, mem, len, class_ctx, member_class_ctx, typeInfo,
            declared);
    }

    //! Checks the access of a write to a member and returns its type, as \a sandbox_write gives
    DLLLOCAL int checkMemberAccessGetTypeInfo(ExceptionSink* xsink, const char* mem,
            const qore_class_private* class_ctx, const qore_class_private*& member_class_ctx,
            const QoreTypeInfo*& typeInfo, SandboxWrite sandbox_write, bool* declared = nullptr) const {
        size_t len = strlen(mem);
        switch (sandbox_write) {
            case SW_SELF:
                return checkMemberAccessGetTypeInfoT<SW_SELF>(xsink, mem, len, class_ctx, member_class_ctx, typeInfo,
                    declared);
            case SW_ALLOWED:
                return checkMemberAccessGetTypeInfoT<SW_ALLOWED>(xsink, mem, len, class_ctx, member_class_ctx,
                    typeInfo, declared);
            case SW_DENIED:
                return checkMemberAccessGetTypeInfoT<SW_DENIED>(xsink, mem, len, class_ctx, member_class_ctx,
                    typeInfo, declared);
            default:
                return checkMemberAccessGetTypeInfoT<SW_CHECK>(xsink, mem, len, class_ctx, member_class_ctx, typeInfo,
                    declared);
        }
    }

    //! Checks a write of a non-public member by the code of class \a class_ctx, which has access to it (qore#6842)
    /** Raises \c SANDBOX-OBJECT-ACCESS-ERROR if sandboxedWriterDenied() refuses the writer; must be called without
        the object's lock

        @return 0 if the write is allowed, -1 if an exception was raised
    */
    DLLLOCAL int checkSandboxedMemberWrite(const char* mem, const qore_class_private* class_ctx,
            ExceptionSink* xsink) const;

    //! Returns true if the code of class \a class_ctx may not write the non-public members of the object (qore#6842)
    /** The code of a class that sandboxed code declared (qore_class_private::isSandboxedCode()) may write a non-public
        member of an object that is not of that class or of a subclass of it only if its sandbox created the object
        (qore_sandbox_current_code_created()); the code of a class that code restricted from a lent domain declared
        never writes one of an object with lent state (lentStateDeniedIntern(), qore#8007).  Looks up the sandboxes
        of the thread: must be called without the object's lock

        @param class_ctx the class of the writing code, or nullptr (no access to non-public members)
    */
    DLLLOCAL bool sandboxedWriterDenied(const qore_class_private* class_ctx) const {
        return class_ctx && qore_owner_rules_active(class_ctx)
            && sandboxedWriterDeniedIntern(*class_ctx);
    }

    //! see sandboxedWriterDenied()
    DLLLOCAL bool sandboxedWriterDeniedIntern(const qore_class_private& class_ctx) const;

    //! Returns true if the code of class \a class_ctx, which sandboxed code did not declare, may not use the
    //! non-public members and methods of the object, which has lent state (qore#8007)
    /** The owner rule of sandboxed code (sandboxedWriterDeniedIntern()) for an object with lent state (lent_state: an
        object that trusted code lent, what its methods create, and copies of them): the code of a class that code
        restricted from a domain that the object is lent for declared (by the parse options of its Program: the file
        system, the network or external information) does not use the non-public members and methods of the object
        through inheritance, unless the object is of that class or of a subclass of it (the restricted code's own
        object).  A builtin class and a class of trusted code are not restricted; the class of a Program that has
        released it is judged by the options that the Program had then.  Takes no lock but the class's data lock
        (qore_class_private::dataLock()), so it can be called with the object's lock held

        @param class_ctx the class of the code, which sandboxed code did not declare
    */
    DLLLOCAL bool lentStateDeniedIntern(const qore_class_private& class_ctx) const;

    //! Returns true if the object has lent state and lentStateDeniedIntern() refuses the code of class \a class_ctx
    //! its non-public members and methods (qore#8007)
    DLLLOCAL bool lentStateDenied(const qore_class_private& class_ctx) const {
        return lent_state && lentStateDeniedIntern(class_ctx);
    }

    //! Raises \c SANDBOX-OBJECT-ACCESS-ERROR for a write of a non-public member that the sandboxed write rule refuses
    DLLLOCAL void raiseSandboxedMemberWriteError(const char* mem, const qore_class_private* class_ctx,
            ExceptionSink* xsink) const;

    //! Returns true if the code of class \a class_ctx may not read the non-public members of the object (qore#7033)
    /** The rule of writes (sandboxedWriterDenied()) applies to reads as well: the code of a class that sandboxed code
        declared reads a non-public member of an object that is not of that class or of a subclass of it only if its
        sandbox created the object, and the code of a class that code restricted from a lent domain declared never
        reads one of an object with lent state (qore#8007).  Looks up the sandboxes of the thread: must be called
        without the object's lock

        @param class_ctx the class of the reading code, or nullptr (no access to non-public members)
    */
    DLLLOCAL bool sandboxedReaderDenied(const qore_class_private* class_ctx) const {
        return sandboxedWriterDenied(class_ctx);
    }

    //! Checks a read of a member by the code of class \a reader_ctx, which has access to it (qore#7033)
    /** Raises \c SANDBOX-OBJECT-ACCESS-ERROR if the member is not public and sandboxedReaderDenied() refuses the
        reader; a load and a branch while no code in the process is sandboxed.  Must be called without the object's
        lock

        @param mem the member
        @param lookup_ctx the class context that the access to the member is looked up with
        @param reader_ctx the class of the reading code

        @return 0 if the read is allowed, -1 if an exception was raised
    */
    DLLLOCAL int checkSandboxedMemberRead(const char* mem, const qore_class_private* lookup_ctx,
            const qore_class_private* reader_ctx, ExceptionSink* xsink) const {
        if (!reader_ctx || !qore_owner_rules_active(reader_ctx)) {
            return 0;
        }
        return checkSandboxedMemberReadIntern(mem, lookup_ctx, *reader_ctx, xsink);
    }

    //! see checkSandboxedMemberRead()
    DLLLOCAL int checkSandboxedMemberReadIntern(const char* mem, const qore_class_private* lookup_ctx,
            const qore_class_private& reader_ctx, ExceptionSink* xsink) const;

    //! Checks a call of a method with the given access on the object by the code of the current class context
    //! (qore#7102)
    /** The code of a class that sandboxed code declared cannot call a non-public method of an object that its sandbox
        did not create, with the exemptions of the sandboxed write and read rules (sandboxedWriterDenied()): calling a
        method of an object is a read or a change of its state that the method's class does not offer to every caller.
        The code of a class that code restricted from a lent domain declared cannot call one of an object with lent
        state that is not of its class or of a subclass of it (lentStateDeniedIntern(), qore#8007).  A call of a
        public method, and one while no code in the process is sandboxed or restricted from a lent domain, costs a
        compare and a load and a branch; while no code is sandboxed, a call of a non-public method by the code of a
        class whose source Program never restricted a lent domain is not checked further either
        (qore_sandboxed_code_active()).  Must be called before the call switches to the method's class context

        @param obj the object of the call
        @param access the access of the method variant called
        @param mname the name of the method, for the exception

        @return 0 if the call is allowed, -1 if \c SANDBOX-OBJECT-ACCESS-ERROR was raised
    */
    DLLLOCAL static int checkSandboxedMethodCall(const QoreObject* obj, ClassAccess access, const char* mname,
            ExceptionSink* xsink) {
        // the process-wide gate first, then the class context's (qore_sandboxed_code_active()) for a non-public method
        if (!__builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0) || access <= Public || !obj
                || !qore_owner_rules_active_for_context()) {
            return 0;
        }
        return checkSandboxedMethodCallIntern(*obj, mname, xsink);
    }

    //! see checkSandboxedMethodCall()
    DLLLOCAL static int checkSandboxedMethodCallIntern(const QoreObject& obj, const char* mname,
            ExceptionSink* xsink);

    //! Returns the class context with which code of class \a class_ctx reads the members of the object as a whole
    /** \a class_ctx, or nullptr (the public members only) if the sandboxed read rule refuses the code the
        non-public members of the object (qore#7033); must be called without the object's lock
    */
    DLLLOCAL const qore_class_private* getWholeObjectReadContext(const qore_class_private* class_ctx) const {
        return sandboxedReaderDenied(class_ctx) ? nullptr : class_ctx;
    }

    //! As getWholeObjectReadContext(), for a thread that holds the object's lock for writing already (qore#7033)
    /** The sandboxes of the thread are not looked up with the object's lock held, so whether the sandbox of the reading
        code created the object is not decided: it fails closed, and the code of a class that sandboxed code declared
        reads the public members only of an object that is not of its class or of a subclass of it
    */
    DLLLOCAL const qore_class_private* getWholeObjectReadContextHeld(const qore_class_private* class_ctx) const {
        return class_ctx && qore_owner_rules_active(class_ctx) && heldReaderDeniedIntern(*class_ctx) ? nullptr
            : class_ctx;
    }

    //! see getWholeObjectReadContextHeld()
    DLLLOCAL bool heldReaderDeniedIntern(const qore_class_private& class_ctx) const;

    //! Returns true if the calling code may read the non-public members of the object as a whole (qore#7033)
    /** For the reads of the whole object that do not depend on a class context (formatting with \c %%y,
        serialization): trusted code (an object that a sandbox owns only for that sandbox), and sandboxed code whose
        sandbox created the object; a load and a branch while no code in the process is sandboxed.  Must be called
        without the object's lock
    */
    DLLLOCAL bool callerReadsNonPublicMembers() const {
        return !qore_sandbox_owner_rules_active() || callerReadsNonPublicMembersIntern();
    }

    //! see callerReadsNonPublicMembers()
    DLLLOCAL bool callerReadsNonPublicMembersIntern() const;

    //! Returns a copy of the members of the object that the calling code may read as a whole (qore#7033)
    /** For formatting: as copyData(), but with the public members only if callerReadsNonPublicMembers() is false or
        a QoreFormatPublicMembersHelper exists in the thread
    */
    DLLLOCAL QoreHashNode* copyDataForCaller(ExceptionSink* xsink, bool throw_exception = true) const;

    //! Removes a member and returns its value
    /** @param check_access false for a member of self (the object of the method or closure whose code removes it),
        which the sandboxed write rule allows (see checkMemberAccessGetTypeInfo())
    */
    //! Takes a member out of the object
    /** @param keep_system_object if true, a member that holds a system constant object is left as it is, and
        \c SYSTEM-OBJECT-ERROR is raised (QoreObject::deleteMemberValue(); qore#6842)
    */
    DLLLOCAL QoreValue takeMember(ExceptionSink* xsink, const char* mem, bool check_access = true,
        bool for_delete = false, bool* exists = nullptr, bool keep_system_object = false);

    //! takeMember() for an lvalue that released the object's lock (finishForCallback()): the removal of a member of an
    //! object that a data breakpoint watches is recorded for the other Programs with the records of the lvalue's
    //! AutoVLock \a vl, when it is destroyed after the operation, once for all the members that it removes (qore#5565)
    DLLLOCAL QoreValue takeMemberForLValue(ExceptionSink* xsink, const char* mem, bool for_delete, bool* exists,
        AutoVLock& vl);

    //! the implementation of takeMember() and takeMemberForLValue(): with \a dw_vl, the record of the removal of a
    //! member of a watched object for the other Programs is made by \a dw_vl, otherwise when the function returns (a
    //! member held in the external storage of a member gate, which cannot be watched, makes it at once)
    DLLLOCAL QoreValue takeMemberImpl(ExceptionSink* xsink, const char* mem, bool check_access, bool for_delete,
        bool* exists, bool keep_system_object, AutoVLock* dw_vl);

    //! Takes the value of a member out of the object's member hash \a odata, which must be locked for writing
    /** A declared member keeps its slot, with no value; the key of a member that the class does not declare is removed,
        as from a hash, so that the object's keys no longer report it (qore#7179).  A missing member is not created.
    */
    DLLLOCAL QoreValue takeMemberValue(QoreHashNode* odata, const char* key, bool declared, bool& exists);

    //! Removes a mixed native/ordinary member slice after detaching its parent lvalue
    DLLLOCAL __attribute__((noinline)) void takeExternalMembers(QoreLValueGeneric& rv, LValueHelper& lvh,
        const QoreListNode* l, bool for_delete);

    DLLLOCAL QoreValue takeMember(LValueHelper& lvh, const char* mem, bool for_delete = false, bool* exists = nullptr);

    DLLLOCAL void takeMembers(QoreLValueGeneric& rv, LValueHelper& lvh, const QoreListNode* l, bool for_delete = false);

    //! takes the members of takeMembers() together, with the object's lock; \a lvh holds no lock (qore#9672)
    /** @param removal the result of checkSharedMemberRemoval()
    */
    DLLLOCAL void takeMembersIntern(QoreLValueGeneric& rv, LValueHelper& lvh, const QoreListNode* l, int removal);

    // Self member access can use external storage for undeclared members of proxy classes.
    DLLLOCAL QoreValue getReferencedMemberForSelf(const char* mem, ExceptionSink* xsink) const;

    //! Gives a copy of \a source, which no other code has yet, the creation provenance of \a source (qore#7033)
    /** @param source the object whose provenance the copy gets
        @param source_frame the provenance frame of \a source if it governed the creation of the copy; nullptr if the
        copy was created without it, for the calling code alone (see setSharedStateProvenance())

        @throw std::bad_alloc
    */
    DLLLOCAL void setCopyProvenance(const qore_object_private& source,
        const QoreSandboxProvenanceHelper* source_frame);

    //! Returns true if a publication of code that no sandbox governs refuses an object of \a cls that the current code
    //! creates for its creator (qore#9647)
    /** @throw std::bad_alloc
    */
    DLLLOCAL static bool isCreatorRefusedByHostPublication(const QoreClass& cls);

    //! Gives an object that shares changeable state with \a source, and which no other code has yet, the creation
    //! provenance of \a source if that is the stricter one (qore#9565)
    /** A builtin method that returns another object for the state of its receiver (an alias) creates it for the calling
        code.  The code that owns \a source can still change the state through \a source, so if a sandbox governs
        \a source, the new object has its provenance and its owner, as a copy of it would, whoever calls the method: the
        checks of a process-wide registration, which read what the object recorded, decide for both objects alike.
        Otherwise the new object keeps those of the calling code, with the restrictions of the creator of \a source if
        no sandbox governs the calling code.

        @throw std::bad_alloc the caller must release the new object
    */
    DLLLOCAL void setSharedStateProvenance(const qore_object_private& source);

    //! Returns the sandbox context that owns the object, or nullptr if no sandbox owns it (qore#6842)
    //! Gives references to the values of the members of the object at every access level, from its internal storage
    //! (also the members of each class, private:internal members), for the value-aware registration checks (qore#7745)
    /** The caller releases the values.  Nothing for a deleted object.

        @param private_data if not nullptr, also gives references to the private data of the object's builtin
        classes, with their class IDs (the caller releases them)

        @param try_lock true to take the object's read lock only if it is free now (for a walk made while the
        calling thread holds the lock of another object, so that the order of the locks cannot deadlock; qore#7882)

        @param names if not nullptr, the name of each member is added, in the order of \a values (the mark trace,
        qore#7882)

        @param skip_cids if not nullptr, the IDs of the classes whose members are not given: the members that these
        classes declare (normal and \c private:internal), which trusted code vouched for (WG_VOUCHED, qore#8992); the
        private data is given

        @return 0 for OK, or a negative value if the members cannot be read now (the values given so far are in
        \a values): QRMV_SELF_LOCKED: the current thread holds the object's write lock or recursive section;
        QRMV_BUSY: the lock is not free (\a try_lock); QRMV_NO_MEMORY: an allocation failed
    */
    DLLLOCAL int getMemberValuesForCheck(std::vector<QoreValue>& values,
            std::vector<std::pair<qore_classid_t, AbstractPrivateData*>>* private_data = nullptr,
            bool try_lock = false, std::vector<std::string>* names = nullptr,
            const qore_vouched_class_ids_t* skip_cids = nullptr, bool* shared_at_read = nullptr) const;

    DLLLOCAL QoreSandboxContext* getSandboxOwner() const {
        return sandbox_owner.load(std::memory_order_acquire);
    }

    //! Gives the IDs of the classes that setVouchedBy() recorded for an object with WG_VOUCHED (qore#8992)
    DLLLOCAL bool getVouchedClassIdsIntern(qore_vouched_class_ids_t& cids) const;

    //! Returns true if the object was created in a detached call (see created_detached)
    DLLLOCAL bool createdDetached() const {
        return created_detached;
    }

    //! Returns true if the code of a sandbox that a publication of host code refuses copied it (see copied_by_tenant)
    DLLLOCAL bool copiedByTenant() const {
        return copied_by_tenant;
    }

    //! Returns the sandboxes that governed the detached creation of the object, or nullptr (see detached_creator)
    DLLLOCAL const QoreSandboxContext* getDetachedCreator() const {
        return detached_creator;
    }

    //! Marks a new object owned by a sandbox if the code that creates it makes it owned (qore#6842)
    /** See qore_creator_is_sandbox_owner(): an object that trusted class code creates in a method of an object that
        the sandbox owns also takes that object's provenance; called by the constructor while sandboxed code exists

        It is the one place where the owner and the provenance of an object differ for a creation in a detached call
        (SandboxManager::callDetached(); qore#7745): the owner is the context that the creation would have recorded
        without the call (\a undetached), which names the trusting managers of the creating code, so the owner rules
        of tenant isolation are not changed by the call; the provenance, which governs the later users of the object,
        stays without them, also when the object takes the owner of the object in whose method it is created

        @param undetached the context that the creation would have recorded outside of a detached call (referenced;
        taken over), or nullptr if the creation was not detached
    */
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD void setCreatorOwnership(QoreSandboxContext* undetached);

    //! the implementation of getReferencedMemberNoMethod() and getReferencedMemberForSelf()
    /** @tparam CheckRead true to check the sandboxed read rule (qore#7033), false for a member of self
    */
    template <bool CheckRead>
    DLLLOCAL QoreValue getReferencedMemberNoMethodIntern(const char* mem, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue getReferencedMemberNoMethod(const char* mem, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue getReferencedMemberNoMethodResolved(const char* mem,
            const qore_class_private* member_class_ctx,
            ExceptionSink* xsink) const;

    //! as getReferencedMemberNoMethodResolved(), for a member that the caller found to have no accessors
    DLLLOCAL QoreValue getReferencedMemberNoMethodResolvedNoAccessor(const char* mem,
            const qore_class_private* member_class_ctx,
            ExceptionSink* xsink) const;

    DLLLOCAL QoreValue getReferencedMemberNoMethodResolvedPrehashed(
            const char* mem, size_t hash,
            const qore_class_private* member_class_ctx,
            ExceptionSink* xsink) const;

    //! Reads the member as getReferencedMemberNoMethodResolvedPrehashed() does for a comparison with the value of
    //! the bits \a bits (qore#8233)
    /** The value is compared under the read lock without a reference, so that the comparison needs no reference of
        its own when the value is identical to the other one: the same bits, not a float (whose NaN compares unequal
        to itself) and not a value that a read evaluates (a weak reference or a reference); any other value is given
        to the caller with a reference in \a value, as getReferencedMemberNoMethodResolvedPrehashed() gives it, also
        the value of an accessor member

        @return 1 if the member holds the value of \a bits (\a value is not set), 0 if \a value holds the member's
        value with a reference, -1 if an exception was raised (the deleted object)
    */
    DLLLOCAL int compareMemberBitsResolvedPrehashed(const char* mem, size_t hash,
            const qore_class_private* member_class_ctx, uint64_t bits, QoreValue& value,
            ExceptionSink* xsink) const;

    //! Reads a member of the object itself, not one held in external storage, to decide if an object must be stored
    /** The member is compared under the read lock without a reference: a reference taken and released again can
        make the collector scan the graph of the object.  An opaque reference is compared by its target.

        The write of a member of a shared or registered object also checks or marks what it stores, so an object that
        the member holds already must be stored again there.  Only a write that would do neither is left out: the
        object that has the member is registered and not shared, no sandbox governs the calling code, and \a o is
        nullptr, a constant of the whole process, or registered with its contents read.  The rule of lent objects
        (GF_LENT_MEMBERS) needs no store: it refuses only objects that the member did not hold before, so the same
        object passes either way.

        @param mem the name of the member
        @param cls the class context for \c private:internal members, as for QoreObject::setMemberValue()
        @param o the object to compare; nullptr to compare with no value
        @param value the value of the member with a reference if \a o must be stored

        @return 1 if the member holds \a o and it need not be stored again (\a value is not set), 0 if \a o must be
        stored (\a value has the member's value), -1 if an exception was raised (the deleted object)
    */
    DLLLOCAL int compareMemberObject(const char* mem, const QoreClass* cls, const QoreObject* o, QoreValue& value,
            ExceptionSink* xsink) const;

    DLLLOCAL int getLValueResolved(const char* key,
            const QoreMemberInfo& info,
            const qore_class_private* class_ctx, LValueHelper& lvh,
            bool for_remove, ExceptionSink* xsink);

    DLLLOCAL int getLValueResolvedPrehashed(const char* key, size_t hash,
            const QoreMemberInfo& info,
            const qore_class_private* class_ctx, LValueHelper& lvh,
            bool for_remove, ExceptionSink* xsink);

    //! Assigns an exact scalar member without generic lvalue bookkeeping.
    /** @param key member name
        @param hash precomputed member-name hash, or 0
        @param info resolved member declaration
        @param member_class_ctx object storage context for the member
        @param value scalar value to assign
        @param expected_type exact scalar type required for both member and value
        @param xsink exception sink
        @return 1 when assigned, 0 when the generic path is required, -1 on error
    */
    DLLLOCAL int tryAssignScalarMemberResolvedPrehashed(const char* key,
            size_t hash, const QoreMemberInfo& info,
            const qore_class_private* member_class_ctx, QoreValue value,
            qore_type_t expected_type, ExceptionSink* xsink);

    //! Runs the destructor and releases the object's data
    /** Lock not held on entry.

        @param ref_taken true if the reference that the deletion holds while the destructor runs has been taken
        already (takeLastDeleteReference() or takeCollectDeleteReference(), when a dereference decided to delete the
        object, or deleteNotPrepared()), false to take it here (an explicit deletion, whose caller holds a reference of
        its own)
    */
    DLLLOCAL void doDeleteIntern(ExceptionSink* xsink, bool ref_taken = false);

    //! Takes the reference that the deletion holds while the destructor runs
    /** Called by the dereference that decided to delete the object, with the object's lock held exclusively, in
        the critical section that marks the object as being destroyed: from then on, a dereference that takes the
        count to zero finds the object being destroyed, and releases a weak reference of the object (see
        robject_dereference_helper::finalDeref()).

        When the deciding dereference released the last reference itself, that release is the deletion's: the count
        is zero, and the release of the deletion's reference is the one that releases the object's base weak
        reference.  When the dereference decided to collect the object with references remaining, which happens when
        all of them are held by other members of its recursive set, they can be released before this, by threads
        that reach the members through weak references; the dereference that took the count to zero then releases
        the base weak reference, so the deletion's reference, taken when the count is zero, takes a weak reference of
        its own for its release, as any reference taken when the count is zero does (customRefIntern()).  Taking the
        reference after the object had been marked, and the deciding dereference had completed, let the count reach
        zero twice: the base weak reference was released twice, which freed the object while weak references to it
        were still held.

        @param refs_remained true if references remained when the dereference decided to delete the object
    */
    //! takes the deletion's reference for a dereference that released the last reference, unless another thread
    //! has taken one since
    /** @return true if the reference was taken; false if another thread has taken a reference (through a weak
        reference) since the count reached zero: the deletion is abandoned, as that thread's last release decides
        again (qore#7509)

        No lock: a reference taken since is held while the count is above zero, which the compare-and-swap sees; one
        taken and released since leaves the count at zero, and its release decides as well (it finds the object
        being destroyed, or decides itself if this dereference abandons).  The object's lock is held exclusively.
    */
    DLLLOCAL bool takeLastDeleteReference() {
        int refs = 0;
        return references.compare_exchange_strong(refs, 1, std::memory_order_acq_rel, std::memory_order_acquire);
    }

    //! takes the deletion's reference for a dereference that decided to collect the object as part of a recursive
    //! set, unless another thread has taken a reference since the decision; lowers collect_pending
    /** @param decided the count with which the collection was decided (RSet::canDelete())
        @param releases RObject::locked_releases, read with that count

        @return true if the reference was taken; false if another thread has taken a reference (through a weak
        reference) since the decision: the collection is abandoned, as that thread's last release decides again
        (qore#7509).  The count alone cannot tell: references counted at the decision can be released since, by
        threads that reached the object through other weak references, while one is taken; but every release made
        since is made in the locking path, which counts it (collect_pending), so the count plus the releases since the
        decision is above \a decided exactly when a reference has been taken since.

        rlck orders this with the releases of the locking path; increments take no lock, and are seen by the
        compare-and-swap.  The object's lock is held exclusively.

        @param others_referenced true if another member or a node of the set has been referenced since the decision
        (RSetDerefHelper::referencedSinceDecision(), qore#7556): the collection is abandoned as well
    */
    DLLLOCAL bool takeCollectDeleteReference(int decided, unsigned releases, bool others_referenced) {
        AutoLocker al(rlck);
        collect_pending.fetch_sub(1, std::memory_order_relaxed);
        if (others_referenced) {
            return false;
        }
        int since = static_cast<int>(locked_releases - releases);
        int refs = references.load(std::memory_order_acquire);
        do {
            if (refs + since > decided) {
                return false;
            }
        } while (!references.compare_exchange_weak(refs, refs + 1, std::memory_order_acq_rel,
            std::memory_order_acquire));
        if (!refs) {
            // the references that remained were released first: see dbg_zero_count_weak_refs
            tRef();
#ifdef DEBUG
            ++dbg_zero_count_weak_refs;
#endif
        }
        return true;
    }

    //! frees the private data, members and class-specific members that were detached from a deleted object
    /** Called without the object's lock, once the object is marked deleted and the storage is detached from it with the
        lock held
    */
    //! releases the private data \a pd, the members \a td and the private:internal members \a tid (if any) of a
    //! deleted object
    DLLLOCAL void cleanup(ExceptionSink* xsink, KeyList* pd, QoreHashNode* td, QoreInternalDataSet* tid);

#ifdef DEBUG
    //! Test hook run by cleanup() once the private data of a deleted object is freed, before its members are released
    /** Tests hold the cleanup of a deleted object here to make a call that another thread makes with the object
        deterministic; see dbg_hold_object_cleanup().
    */
    typedef void (*dbg_cleanup_t)(QoreObject& obj);
    DLLLOCAL static std::atomic<dbg_cleanup_t> dbg_cleanup_hook;

    //! Test hook run by setPrivate() before it takes the object's lock
    /** Tests hold a construction here to delete the object from another thread; see dbg_hold_object_private_data().
    */
    DLLLOCAL static std::atomic<dbg_cleanup_t> dbg_set_private_hook;
    //! called when an object has been given private data, after its lock; for tests
    DLLLOCAL static std::atomic<dbg_cleanup_t> dbg_private_set_hook;
#endif

    //! Invalidate an incomplete object while its owner keeps its reference alive.
    /** Clears member and native storage without calling user destructors or
        consuming the caller's reference. Failed graph deserialization uses this
        before releasing any indexed owners, so cycles cannot retain partial objects.
    */
    DLLLOCAL void obliterateMembers(ExceptionSink* xsink);

    //! marks the object as deleted, and detaches and releases its members and private data; no destructor is called
    /** @param sl holds the object's rsection; it is released before the values are released, or, when this object
        was in a valid recursive set, handed over to cleanupInValidSet() (stay_locked()), which releases it
    */
    DLLLOCAL void invalidateIntern(QoreSafeVarRWWriteLocker& sl, ExceptionSink* xsink);

    //! Releases the members of an object deleted in a valid recursive set and rechecks the set's other members
    /** Called by a deletion after it marked the object deleted and detached its members, with the object's rsection
        still held exclusively and handed over by the caller (QoreSafeVarRWWriteLocker::stay_locked()); takes the
        object out of its set and invalidates the set with the rsection held, keeping the other members, then releases
        the rsection itself and releases the object's members and rechecks the members kept (see RSetOrphans).  A
        function of its own, which owns the kept members (an array) and releases the rsection, so that the deletion of
        an object outside a valid set neither passes its locker to this out-of-line call nor puts the kept members on
        its frame, and so runs the instructions that it ran before, with no larger a frame nor a stack-protector check
        (qore#9077, qore#9506).  The rsection is held continuously from the caller through the invalidation, so there
        is no release/retake window.
    */
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD void cleanupInValidSet(ExceptionSink* xsink, KeyList* pd,
            QoreHashNode* td, QoreInternalDataSet* tid);

    //! Consume the failed construction's reference, including the usual cycle check.
    /** The object is deleted by doDeleteIntern() without its destructor, which would use members that the failed
        construction did not make, or, for a copy whose copy methods did not end, members that belong to its source; a
        copy whose members could not be copied can have no member hash (qore#8772)
    */
    DLLLOCAL void obliterate(ExceptionSink* xsink) {
        // Another owner of self can perform the eventual deletion, including an explicit delete.
        construction_failed.store(true, std::memory_order_release);
        // that owner can be code that the constructor gave the object to: the rules for member writes that it set are
        // in force for the object then too (qore#9701)
        finishMemberRulesAfterFailure(xsink);
        obj->deref(xsink);
    }

    //! Marks a copy whose copy methods are about to run: its deletion skips the destructors, as in obliterate()
    /** No other code has the copy yet, so that nobody can see it without the mark before endCopyMethods() */
    DLLLOCAL void beginCopyMethods() {
        construction_failed.store(true, std::memory_order_relaxed);
    }

    //! The copy methods ended well: the copy has what its destructors release
    /** A deletion in another thread at the same time runs the destructors or not, depending on what it reads (once, in
        doDeleteIntern())
    */
    DLLLOCAL void endCopyMethods() {
        construction_failed.store(false, std::memory_order_release);
    }

    DLLLOCAL void doPrivateException(const char* mem, ExceptionSink* xsink) const {
        xsink->raiseException("PRIVATE-MEMBER", "'%s' is a private member of class '%s'", mem,
            qore_class_private::get(*theclass)->memberDiagnosticName());
    }

    DLLLOCAL void doPublicException(const char* mem, ExceptionSink* xsink) const {
        xsink->raiseException("INVALID-MEMBER", "'%s' is not a registered member of class '%s'", mem,
            qore_class_private::get(*theclass)->memberDiagnosticName());
    }

    DLLLOCAL virtual const char* getName() const override {
        return theclass->getName();
    }

    DLLLOCAL virtual void deleteObject() override {
        // Defense in depth: firing deleteObject() while the object is still inside its own user
        // destructor (data/cdmap/rset not yet cleared in doDeleteIntern) means a tDeref somewhere
        // took tRefs to zero too early — almost always a self-weak-ref pattern in private data
        // (the SocketPollOperationBase case).  Catch this specifically; the default
        // ~qore_object_private asserts would also trip but with a less informative message.
        assert(!(in_destructor && data) && "reentrant deleteObject during execDestructor — "
            "a tDeref dropped tRefs to zero while the user destructor was still running; "
            "suspect a self-weak-ref in private data (e.g. SocketPollOperationBase)");
        delete obj;
    }

    DLLLOCAL virtual void releaseCycleReference(ExceptionSink* xsink) override {
        customDeref(xsink, false);
    }

    DLLLOCAL virtual bool isValidImpl() const override {
        if (status != OS_OK || in_destructor) {
            printd(QRO_LVL, "qore_object_intern::isValidImpl() this: %p cannot delete graph obj status: %d "
                "in_destructor: %d\n", this, status.load(), (int)in_destructor.load());
            return false;
        }
        return true;
    }

    //! Private data containers hold values that their own methods change without scanning this object
    DLLLOCAL virtual bool valuesCanChangeWithoutScan() const override {
        return scan_private_data.load(std::memory_order_relaxed) != 0;
    }

    DLLLOCAL virtual bool scanMembersIntern(RSetHelper& rsh, QoreHashNode* odata);

    DLLLOCAL virtual bool scanMembers(RSetHelper& rsh) override;

    // always called in the rsection lock, which a scan that changes nothing holds in shared mode
    DLLLOCAL virtual bool needsScan(bool scan_now) override {
        assert(rml.checkRSectionHeld());
        printd(5, "qore_object_private::needsScan() scan_count: %d scan_private_data: %d scan_now: %d\n",
            getScanCount(), scan_private_data.load(std::memory_order_relaxed), scan_now);

        // the status cannot change while this lock is held
        if ((!getScanCount() && !scan_private_data.load(std::memory_order_relaxed)) || status != OS_OK) {
            return false;
        }

        // Starting a scan at an object with real references is still deferred by checkDeferScan().
        // Once a scan has reached this object, however, its outgoing edges are needed to establish the
        // complete cycle. Skipping them can omit a live owner of a shared container from the rset,
        // allowing the objects behind that container to be collected while the owner is still in use.
        // The r-section protects the member walk; real references remain external to the resulting rset.
        AutoLocker al(rlck);
        if (rrefs) {
            deferred_scan = true;
        } else if (scan_now) {
            deferred_scan = false;
        }
        return true;
    }

    //! merges the members of the object that the current class context can use into \a hash
    DLLLOCAL void mergeDataToHash(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink) const;

    //! merges the members of the object that the current class context can use into \a hash when this thread holds
    //! the object's lock for writing already (the lvalue of the merge is a member of this object; qore#7107)
    DLLLOCAL void mergeDataToHashHeld(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink) const;

    //! returns true if the object has private data of the class \a key
    /** with the lock, as other code can have an object whose constructors still run, and can delete it (setPrivate())
    */
    DLLLOCAL bool checkData(qore_classid_t key) const {
        QoreSafeVarRWReadLocker sl(rml);
        return privateData && privateData->checkData(key);
    }

    //! Gives the object the private data of the class \a key; the object takes the reference
    /** Other code can have the object already, as a constructor of a class inherited before can publish it, and can
        delete it at any time.  The private data given to an object that is already deleted stays with it until its last
        reference is released (customDerefSlow()); nobody else gets it, as every reader looks at the status first.  It
        is told here that the object is deleted (AbstractDestructorPrivateData::objectReleased()), while the caller
        still holds what it gave to the private data and to the members, which were released with the object.  If the
        object is deleted after this call, the private data can be released at once: a caller that goes on using it
        needs a reference of its own, taken before the call.
    */
    DLLLOCAL void setPrivate(qore_classid_t key, AbstractPrivateData* pd) {
#ifdef DEBUG
        if (dbg_cleanup_t hook = dbg_set_private_hook.load(std::memory_order_acquire)) {
            hook(*obj);
        }
#endif
        bool late;
        {
            QoreSafeVarRWWriteLocker sl(rml);
            setPrivateUnlocked(key, pd);
            late = status == OS_DELETED;
        }
        if (late) [[unlikely]] {
            tellLatePrivateData(key);
        }
#ifdef DEBUG
        if (dbg_cleanup_t hook = dbg_private_set_hook.load(std::memory_order_acquire)) {
            hook(*obj);
        }
#endif
    }

    //! The same without the lock: only for an object that no other code has yet, or with the object's lock held
    DLLLOCAL void setPrivateUnlocked(qore_classid_t key, AbstractPrivateData* pd) {
        if (!privateData) {
            privateData = new KeyList;
        }
        printd(5, "qore_object_private::setPrivateUnlocked() this: %p 2:privateData: %p (%s) key: %d pd: %p\n", this,
            privateData, theclass->getName(), key, pd);
        privateData->insert(key, pd);
        addVirtualPrivateData(key, pd);
    }

    //! Tells the private data of the class \a key, given to an object that was deleted, that the object is deleted
    /** Only the thread that constructs or copies the object uses the list of an object that is marked deleted, and it
        holds a reference to the object, so the list is read without the lock.  An exception that the release of a value
        raises goes to the default handler and not to the caller, whose constructor or copy method has not failed
    */
    DLLLOCAL QORE_INTERN_NOINLINE void tellLatePrivateData(qore_classid_t key);

    // add virtual IDs for private data to class list
    DLLLOCAL void addVirtualPrivateData(qore_classid_t key, AbstractPrivateData* apd);

    //! removes the private data of the given class from the object and returns it; the caller owns it
    /** Raises OBJECT-ALREADY-DELETED and returns nullptr if the object is deleted, also while its private data is freed
    */
    DLLLOCAL AbstractPrivateData* getAndRemovePrivateData(qore_classid_t key, ExceptionSink* xsink) {
        QoreSafeVarRWWriteLocker sl(rml);
        if (status == OS_DELETED) {
            qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
            return nullptr;
        }
        return privateData ? privateData->getAndRemovePtr(key) : nullptr;
    }

    DLLLOCAL AbstractPrivateData* getReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const;

    DLLLOCAL AbstractPrivateData* tryGetReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const;

    //! Returns referenced private data for a deterministic garbage collection scan, or nullptr
    /** Never raises an exception.  A scan probes every scannable object for each private data type that can hold
        references, so an object of another class (or one already deleted) is the normal case, not an error.

        Raising here would also capture a call stack, and call stack capture calls external language stack
        location helpers - the Python helper acquires the GIL - while the scan holds r-sections that other threads
        wait for.  A thread holding the GIL and waiting for such an object then deadlocks with the scan.

        @param key the class ID of the private data to return

        @return the referenced private data (the caller must dereference it), or nullptr if the object is deleted
        or has no private data for \a key
    */
    DLLLOCAL AbstractPrivateData* getScanPrivateData(qore_classid_t key) const;

    //! Reports the values of the private data registered with addPrivateDataScan() to a scan
    /** @param rsh the scan
        @param xsink receives private data dereferences only; see scanMembers()

        @return true if the scan must end
    */
    DLLLOCAL bool scanRegisteredPrivateData(RSetHelper& rsh, ExceptionSink& xsink);

    DLLLOCAL QoreValue evalBuiltinMethodWithPrivateData(const QoreMethod& method,
            const BuiltinNormalMethodVariantBase* meth, const QoreListNode* args, RuntimeConfig& rc,
            ExceptionSink* xsink);

    // no locking necessary; if class_ctx is non-null, an internal member is being initialized
    DLLLOCAL QoreValue& getMemberValueRefForInitialization(const char* member, const qore_class_private* class_ctx);

    //! returns member data of the object (or 0 if there's an exception)
    /** private members are excluded if called outside the class, caller owns the QoreHashNode reference returned

        @param xsink if an error occurs, the Qore-language exception information will be added here
        @param class_ctx class scope of the code requesting the members
        @return member data of the object
    */
    DLLLOCAL QoreHashNode* getRuntimeMemberHash(ExceptionSink* xsink,
        const qore_class_private* class_ctx = runtime_get_class()) const;

    //! returns the names of the members that the calling code can see, as the keys of getRuntimeMemberHash() (#7048)
    /** raises an exception and returns nullptr if the object has been deleted

        @param xsink if an error occurs, the Qore-language exception information will be added here
        @return the names of the members, caller owns the reference returned
    */
    DLLLOCAL QoreListNode* getRuntimeMemberList(ExceptionSink* xsink) const;

    //! returns the number of the members that the calling code can see, as the size of getRuntimeMemberHash() (#7048)
    /** returns 0 if the object has been deleted

        @return the number of the members
    */
    DLLLOCAL int64 getRuntimeMemberCount() const;

    //! getRuntimeMemberList() for a class with non-public members or an object with internal data
    DLLLOCAL QORE_INTERN_NOINLINE QoreListNode* getRuntimeMemberListSlow(ExceptionSink* xsink) const;

    //! getRuntimeMemberCount() for a class with non-public members or an object with internal data
    DLLLOCAL QORE_INTERN_NOINLINE int64 getRuntimeMemberCountSlow() const;

    //! returns @ref true if the calling code can see a member of the object; stops at the first one (#7048)
    DLLLOCAL bool hasRuntimeMembers() const;

    //! returns the first name of getRuntimeMemberList() for the class context; the object's lock must be held
    /** the name is valid while the lock is held
    */
    DLLLOCAL const char* getFirstRuntimeMemberKeyIntern(const qore_class_private* class_ctx) const;

    DLLLOCAL void incScanCount(int dt) {
        assert(dt);
#ifdef QORE_DEBUG_OBJ_REFS
        printd(QORE_DEBUG_OBJ_REFS, "qore_object_private::incScanCount() this: %p dt: %d: %d -> %d\n", this, dt,
            obj_count, obj_count + dt);
#endif
        assert(obj_count || dt > 0);
        obj_count += dt;
    }

    DLLLOCAL unsigned getScanCount() const {
        return obj_count;
    }

    DLLLOCAL VRMutex* getGate() const {
        return &gate;
    }

    /*
    DLLLOCAL static bool hackId(const QoreObject& obj) {
        if (!obj.priv->data)
            return false;
        const AbstractQoreNode* n = obj.priv->data->getKeyValue("name");
        if (n && n->getType() == NT_STRING && strstr(reinterpret_cast<const QoreStringNode*>(n)->getBuffer(),
            "http-test"))
            return true;
        return false;
    }
    */

    // custom reference handler - unlocked
    /** @param real if the reference is "real" (i.e. cannot be part of a recursive cycle) or not
    */
    DLLLOCAL void customRefIntern(bool real);

    // custom dereference handler - unlocked
    /** @param real if the dereference is "real" (i.e. cannot be part of a recursive cycle) or not
    */
    DLLLOCAL void customDeref(ExceptionSink* xsink, bool real);

    //! Slow path of customDeref() once tryFastDeref() declines (qore#9629); split out of line so the lock-free
    //! fast path has no stack frame, canary, callee-saved spills, or retry-list guard overhead
    DLLLOCAL QORE_INTERN_NOINLINE void customDerefSlow(ExceptionSink* xsink, bool real, int fast);

    //! Runs the destructor and releases the object's data; see RObject::deleteOrDefer()
    DLLLOCAL virtual void deleteNow(ExceptionSink* xsink) override {
        // only a dereference that decided to delete the object defers or makes its deletion, and it has taken the
        // deletion's reference (takeLastDeleteReference(), takeCollectDeleteReference())
        doDeleteIntern(xsink, true);
    }

    DLLLOCAL void activateReleaseBudget(QoreObjectReleaseBudgetGuard& guard) const override;

    DLLLOCAL void fastDeref();

    //! starts a call of the method @a mname of the class @a cls on the object
    /** raises "cannot call <class>::<method>() on an object that has already been deleted" if the object has been
        deleted (issue #5824), naming @a cls, or the object's class if there is none; also for a method call that
        another thread makes once the object's last reference has been released and its destructor runs, or its
        members are deleted (qore#7509; see refusesCallLocked()): the destructor's own calls are made

        @return 0 if the call was started, -1 if it was refused (an exception was raised)
    */
    DLLLOCAL int startCall(const qore_class_private* cls, const char* mname, ExceptionSink* xsink);

    //! the part of startCall() for an object that is being destroyed or has been deleted: \a st is its status
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD int startCallSlow(int st, const qore_class_private* cls,
            const char* mname, ExceptionSink* xsink);

    //! returns true if a method call of the current thread on the object is refused (qore#7509)
    /** The object has been deleted, or another thread destroys it after its last reference was released (its
        destructor runs, or its members are deleted when the destructor has returned): a call that reached it through
        a weak reference would use the members while they are deleted.  The destructor's own calls are not refused,
        nor are calls while an explicit \c delete runs, which every holder of a strong reference can make (the status
        is then the deleting thread's, but no last reference was released).  Reads the status with the object's lock
        held, as a deletion abandoned because of a reference taken before it undoes its marking with the lock held.
    */
    DLLLOCAL bool refusesCallLocked() const;

    //! Returns 0 if a fast call path may enter the object, -1 if it has been deleted, 1 if the call must take the
    //! path of startCall() (the object is being destroyed by another thread, qore#7509)
    /** For the call paths that enter an object without startCall() (the IR interpreter's inline calls, the runtime's
        fast method calls, native method entries and AOT member method paths), which hold a reference to the object
        while the call runs: the reference was taken before (customRefIntern(), whose increment acquires the marking of
        a deletion that decided before it: see customDeref()), or another thread keeps the object for the call.  The
        status is read once, and no atomic operation is added for an object that is not being destroyed.
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static int checkFastCallEntry(const QoreObject* obj) {
        int st = obj->priv->status.load(std::memory_order_relaxed);
        if (st == OS_OK) [[likely]] {
            return 0;
        }
        return checkFastCallEntrySlow(st);
    }

    //! the part of checkFastCallEntry() for an object that is not OS_OK
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD static int checkFastCallEntrySlow(int st);

    //! Returns true if a call of a method of the object from \a caller_pgm that enters another Program must take the
    //! generic call path
    /** Such a call of a capability (\c capability_origin) from code that can be restricted marks the context that it
        enters as a grant (ProgramThreadCountContextHelper::set()), whose frame snapshots the runtime parse options
        override of the call (the restrictions of a sandboxed caller): the generic call path (CodeEvaluationHelper)
        sets the override before the frame, but the fast method paths of the JIT runtime and the IR interpreter set it
        after they have entered the Program, so the override's new generation would count the caller's restrictions
        inside the frame, and the method would lend nothing (fails closed).  These paths therefore leave such calls to
        the generic path (qore#7052, qore#5719).  In a process where no Program ever had a restriction, nothing is
        lent (qore_program_restrictions_seen), calls within a Program never read the flag, and the calls that need no
        frame (the host's own calls, calls from module code: qore_lent_method_fast_call_needs_frame(), out of line)
        keep the fast paths.  The test of the calling code is made before the Program is entered, as set() makes it
        after the entry; if the entry made a frame needed that this test did not find, the call would only fail
        closed.
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static bool fastMethodCallMayEnterCapability(const QoreObject* obj,
            const QoreProgram* caller_pgm) {
        return qore_program_restrictions_seen.load(std::memory_order_relaxed) && obj->priv->capability_origin
            && qore_lent_method_fast_call_needs_frame(caller_pgm);
    }

    //! takes a reference to the object for a call that runs without one if the object has been deleted
    /** For a call of a closure created in a method: the closure keeps its object through a weak reference, and a
        call of it runs whether or not the object has been deleted (issue #1303); the closure's code raises
        \c OBJECT-ALREADY-DELETED where it uses the object.  The test and the reference are one step, so that a
        deletion made meanwhile in another thread never makes the call raise (qore#7555).

        @return true if a reference was taken, which the call releases (endCall()); false if the object has been
        deleted
    */
    DLLLOCAL bool tryStartCall(ExceptionSink* xsink);

    //! checks a call of the method @a mname of the class @a cls on the current object, which takes no reference
    /** raises the error of startCall() if the object has been deleted (by the arguments of the call: the call itself
        checks it before them); the status changes to OS_DELETED only after the destructor has run, so the destructor's
        calls on the object are not affected (issue #5824)

        @return -1 if the error was raised, 0 if not
    */
    DLLLOCAL int checkCurrentObjectCall(const qore_class_private* cls, const char* mname, ExceptionSink* xsink) {
        if (status == OS_DELETED) {
            raiseDeletedCall(cls, mname, xsink);
            return -1;
        }
        return 0;
    }

    //! returns true if a call on this object would be refused with OBJECT-ALREADY-DELETED
    /** The caller must hold a strong reference to the object taken before calling this method so that its acquire
        synchronizes with any concurrent customDeref() marking (qore#7509, qore#10126).
    */
    DLLLOCAL bool refusesCall() const {
        int st = status.load(std::memory_order_relaxed);
        if (st == OS_OK) {
            return false;
        }
        if (st == OS_DELETED) {
            return true;
        }
        if (st == getDestroyingStatus()) {
            return false;
        }
        return refusesCallLocked();
    }

    //! raises the error of a call of the method @a mname of the class @a cls on the object, which has been deleted
    // the error path of startCall() and checkCurrentObjectCall(), kept out of the code that every call runs
    DLLLOCAL QORE_INTERN_NOINLINE void raiseDeletedCall(const qore_class_private* cls, const char* mname, ExceptionSink* xsink) const;

    DLLLOCAL void endCall(ExceptionSink* xsink);

    DLLLOCAL int checkClosureSelfValid(ExceptionSink* xsink);

    DLLLOCAL int refClosureSelfForBackground(ExceptionSink* xsink);

    // increments the real reference count without incrementing the actual reference count
    // (i.e. turns the current not real reference into a "real" reference; one that cannot
    // participate in recursive graphs)
    DLLLOCAL void setRealReference();

    // decrements the real reference count without decrementing the actual reference count
    DLLLOCAL void unsetRealReference();

    DLLLOCAL const char* getClassName() const {
        return theclass->getName();
    }

    DLLLOCAL static QoreValue evalBuiltinMethodWithPrivateData(QoreObject& obj, const QoreMethod& method,
            const BuiltinNormalMethodVariantBase* meth, const QoreListNode* args, RuntimeConfig& rc,
                ExceptionSink* xsink) {
        return obj.priv->evalBuiltinMethodWithPrivateData(method, meth, args, rc, xsink);
    }

    DLLLOCAL static qore_object_private* get(QoreObject& obj) {
        return obj.priv;
    }

    DLLLOCAL static const qore_object_private* get(const QoreObject& obj) {
        return obj.priv;
    }

    DLLLOCAL static QoreValue takeMember(QoreObject& obj, ExceptionSink* xsink, const char* mem,
            bool check_access = true, bool for_delete = false) {
        return obj.priv->takeMember(xsink, mem, check_access, for_delete);
    }

    DLLLOCAL static QoreValue takeMember(QoreObject& obj, LValueHelper& lvh, const char* mem, bool for_delete = false) {
        return obj.priv->takeMember(lvh, mem, for_delete);
    }

    DLLLOCAL static void takeMembers(QoreObject& o, QoreLValueGeneric& rv, LValueHelper& lvh, const QoreListNode* l,
            bool for_delete = false) {
        o.priv->takeMembers(rv, lvh, l, for_delete);
    }

    DLLLOCAL static int getLValue(const QoreObject& obj, const char* key, LValueHelper& lvh,
            const qore_class_private* class_ctx, bool for_remove, ExceptionSink* xsink) {
        return obj.priv->getLValue(key, lvh, class_ctx, for_remove, xsink);
    }

    //! see getSelfLValue()
    DLLLOCAL static int getSelfLValue(const QoreObject& obj, const char* key, LValueHelper& lvh,
            const qore_class_private* class_ctx, bool for_remove, ExceptionSink* xsink) {
        return obj.priv->getSelfLValue(key, lvh, class_ctx, for_remove, xsink);
    }

    //! Returns true if the object has not been deleted: QoreObject::isValid(), inline for the check of a call's target
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static bool isValidInline(const QoreObject* obj) {
        return obj->priv->status.load(std::memory_order_relaxed) != OS_DELETED;
    }

    //! Returns the class of the object, inline (it does not change)
    DLLLOCAL static const QoreClass* getClassInline(const QoreObject* obj) {
        return obj->priv->theclass;
    }

    //! Returns true if the object has not been deleted and is of one of the classes given, which a method resolved at
    //! parse time is called on without being looked up by name (AbstractMethodCallNode::exec(), issue #5824)
    //! (always inlined: it is the inline part of every check of a call's target)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE static bool isValidOfClass(const QoreObject* obj, const QoreClass* qc,
            const QoreClass* method_qc, bool any_class = false) {
        if (any_class) {
            return isValidInline(obj);
        }
        if (!qc) {
            return false;
        }
        const QoreClass* cls = obj->priv->theclass;
        return (cls == qc || cls == method_qc) && isValidInline(obj);
    }

    //! The byte offset of the class pointer in an object's private data, for JIT code (QoreJITObjectLayout)
    DLLLOCAL static uint32_t getClassOffset() {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
        return static_cast<uint32_t>(offsetof(qore_object_private, theclass));
#pragma GCC diagnostic pop
    }

    //! The byte offset of an object's private data pointer, for JIT code (QoreJITObjectLayout)
    DLLLOCAL static uint32_t getPrivOffset() {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
        // QoreObject has single, non-virtual inheritance: offsetof() gives the member's offset
        return static_cast<uint32_t>(offsetof(QoreObject, priv));
#pragma GCC diagnostic pop
    }

    //! The byte offset of the status in an object's private data, for JIT code (QoreJITObjectLayout)
    DLLLOCAL static uint32_t getStatusOffset() {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
        // qore_object_private has single, non-virtual inheritance: offsetof() gives the member's offset
        return static_cast<uint32_t>(offsetof(qore_object_private, status));
#pragma GCC diagnostic pop
    }

    DLLLOCAL static QoreStringNode* firstKey(QoreObject* obj, ExceptionSink* xsink) {
        return obj->priv->firstKey(xsink);
    }

    DLLLOCAL static QoreStringNode* lastKey(QoreObject* obj, ExceptionSink* xsink) {
        return obj->priv->lastKey(xsink);
    }

    DLLLOCAL static unsigned getScanCount(const QoreObject& o) {
        return o.priv->getScanCount();
    }

    DLLLOCAL static void incScanCount(const QoreObject& o, int dt) {
        o.priv->incScanCount(dt);
    }
};

class qore_object_lock_handoff_helper {
private:
    qore_object_private* pobj;
    AutoVLock& vl;

public:
    DLLLOCAL qore_object_lock_handoff_helper(qore_object_private* n_pobj, AutoVLock& n_vl) : pobj(n_pobj), vl(n_vl) {
        if (pobj->obj == qore_auto_vlock_ops(vl).getObject()) {
            assert(qore_auto_vlock_ops(vl).getRWL() == &pobj->rml);
            qore_auto_vlock_ops(vl).clear();
            return;
        }

        // reference current object
        pobj->obj->tRef();

        // unlock previous lock and release from AutoVLock structure
        vl.del();

        // lock current object
        qore_var_rwlock_ops(pobj->rml).wrlock();
    }

    //! hands the lock of the lvalue \a lvh over to the object
    /** The lock of the changes through weak references that \a lvh holds (LValueHelper::lockWeakWrite(), qore#9641) is
        released after the object is referenced and before the lock of the lvalue is, so that the lock of the object
        is never taken with it held (another thread takes them in the other order: the lock of a member that holds a
        weak reference, then the lock of the container)
    */
    DLLLOCAL qore_object_lock_handoff_helper(qore_object_private* n_pobj, LValueHelper& lvh);

    DLLLOCAL ~qore_object_lock_handoff_helper() {
        // unlock if lock not saved in AutoVLock structure
        if (pobj) {
            //printd(5, "Object lock %p unlocked (handoff)\n", &pobj->rml);
            pobj->rml.unlock();
            pobj->obj->tDeref();
        }
    }

    DLLLOCAL void stayLocked() {
        qore_auto_vlock_ops(vl).set(pobj->obj, &pobj->rml);
        pobj = nullptr;
    }
};

//! The check of a value that a method stores in the private data of its object with a lock of that data (qore#9766)
/** For the private data of a class whose values are data (a Queue or a Channel): code that a sandbox governs stores
    only plain data or objects that are registered too in an object that a process-wide registration accepted
    (qore_check_registered_object_change() with \c QRCK_DATA).

    The method can wait before it stores the value (for room), and the object can be registered meanwhile, so the
    registration of the object is tested with the lock held, right before the store and with no wait in between:

    @code{.cpp}
lock();
while (true) {
    if (check.neededLocked()) {
        unlock();               // the check can wait and run other code
        if (check.run(xsink)) {
            return -1;          // refused; pass on a wake-up that this thread used up
        }
        lock();
        continue;               // the state can have changed: test it again
    }
    if (has_room) {
        break;
    }
    wait();                     // for the rest of the timeout; releases the lock
}
store();
unlock();
    @endcode

    No order of a registration and a store lets a value pass unchecked.  A registration marks the object first, and
    reads the values of its private data afterwards, with the same lock (qore_host_recheck_marked()):
    - if the store has the lock first, the registration finds the value and judges it
    - if the registration has the lock first, its mark was made before it released the lock, and the store sees it, as
      it took the lock later: the lock orders the two, and the mark's own release and acquire order is not needed for
      this

    The registration does not wait for the method, as nothing pins the object: a thread that waits for room does not
    delay it.  A value is checked once: a check that allowed it stays valid, as an object that is registered stays
    registered.
*/
class QoreStoredValueCheck {
public:
    //! @param self the object of the private data
    //! @param value the value to store; the caller keeps it referenced
    //! @param what what the caller tries to do, phrased for an object (ex: \c "push a value to")
    DLLLOCAL QoreStoredValueCheck(const QoreObject* self, const QoreValue& value, const char* what)
            : self(self), value(value), what(what) {
    }

    QoreStoredValueCheck(const QoreStoredValueCheck&) = delete;
    QoreStoredValueCheck& operator=(const QoreStoredValueCheck&) = delete;

    //! Returns true if run() must be called before the value is stored; called with the lock of the private data held
    DLLLOCAL bool neededLocked() const {
        return !checked && qore_object_private::get(*self)->isRegistered();
    }

    //! Checks the value; called with no lock held; returns -1 if an exception was raised (the value is refused)
    DLLLOCAL int run(ExceptionSink* xsink) {
        if (qore_check_registered_object_change(self, QRCK_DATA, &value, 1, what, xsink)) {
            return -1;
        }
        checked = true;
        return 0;
    }

private:
    const QoreObject* self;
    const QoreValue& value;
    const char* what;
    bool checked = false;
};

#endif
