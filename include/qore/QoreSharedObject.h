/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreSharedObject.h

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

#ifndef _QORE_QORE_SHARED_OBJECT_H
#define _QORE_QORE_SHARED_OBJECT_H

/** @file QoreSharedObject.h
    The C++ API of the objects shared by every Program of the process (qore#7669)

    The C++ counterpart of SandboxManager::createsSharedObjects(), SandboxManager::canShareObjects(),
    SandboxManager::shareObject(), SandboxManager::isSharedObject(), SandboxManager::checkSharedObjectChange(),
    SandboxManager::checkSharedObjectCallback() and SandboxManager::updateSharedObject(), with the same semantics,
    for binary modules that create objects that every Program can reach (a registry, a cache, a client shared between
    Programs).  Included by qore/Qore.h; available if \c _QORE_HAS_SHARED_OBJECT_API is defined.

    Restricted code is code that a restricting sandbox governs (one that does not trust its code: it refuses
    uncontrolled APIs, see QoreSandboxManager::trustsUncontrolledApis()), the code of a Program sandboxed without a
    manager, and code that acts for such code; code that a trusted (governed) sandbox governs is sandboxed but not
    restricted, and creates and changes shared objects as trusted code does (qore#7737).

    No C++ exception leaves these functions: a failure is raised in the ExceptionSink given, and the predicates fail
    closed.

    @since %Qore 3.0
*/

#include <qore/common.h>

class QoreObject;
class ResolvedCallReferenceNode;
class ExceptionSink;
class QoreValue;

//! Returns true if what the calling code creates may be shared by every Program of the process
/** As SandboxManager::createsSharedObjects(): true if the calling code is not restricted; fails closed in the other
    direction than the sandbox checks: true if the sandbox that governs the code cannot be resolved, so that the object
    is treated as shared and restricted code cannot change it.  It reveals only whether the calling code is restricted.

    A module calls it where it creates an object for its caller (for example in the constructor of a builtin class),
    and marks the object with qore_share_object() if it returns true.

    @since %Qore 3.0
*/
DLLEXPORT bool qore_caller_creates_shared_objects();

//! Returns true if the calling code may mark objects as shared with qore_share_object()
/** As SandboxManager::canShareObjects(): code that is not restricted may, and so may code in an update
    scope of a shared object (see qore_update_shared_object() and SandboxManager::updateSharedObject()), as long as it
    does not run for restricted code that the scope's code called.  Fails closed: false if it cannot be decided

    @since %Qore 3.0
*/
DLLEXPORT bool qore_caller_can_share_objects();

//! Marks an object as shared by every Program of the process, so that restricted code cannot change or delete it
/** As SandboxManager::shareObject(): code that is restricted or acts for restricted code then cannot change the
    object's members or delete it (\c SHARED-OBJECT-ERROR); the C++ methods of its class that change its private
    data check the caller with qore_check_shared_object_change() first.  The mark is permanent; only code that may
    share objects (qore_caller_can_share_objects()) can set it.

    The code that shares the object vouches for the members that the builtin class whose method calls this function
    declares, if it is a class of the object (not for those of a subclass that Qore code declares, nor for any when no
    builtin method calls it): the checks of published values of code that no sandbox governs
    (qore_check_published_objects()) do not read those members when they reach the object below the value that they
    check, and read every member that a subclass or a base class declares (qore#8992).  A registry that shares a value
    only to check it next uses
    qore_share_object(QoreObject*, bool, ExceptionSink*) with \a checked false, so that a refused check leaves no
    object that later checks stop at.

    @param obj the object to mark
    @param xsink raises \c SHARED-OBJECT-ERROR if \a obj is null or the calling code cannot share objects

    @return 0 if the object is marked, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_share_object(QoreObject* obj, ExceptionSink* xsink);

//! Marks an object as shared by every Program of the process, as qore_share_object(), vouching for it as asked
/** As SandboxManager::shareObject() with its \c checked argument (qore#8992)

    @param obj the object to mark
    @param checked true: the checks of published values of code that no sandbox governs do not read the members that
    the builtin class whose method calls this function declares, as with qore_share_object(); false: no member is
    vouched for, and the object counts as checked only once a check that walked it has passed, as for a value that the
    caller checks next with qore_check_published_objects() or qore_freeze_published_objects().  Code that a sandbox
    governs, and restricted code, vouch for nothing; a write of a vouched member by the code of another class (or of
    none) drops the vouch of the class that declares it
    @param xsink raises \c SHARED-OBJECT-ERROR if \a obj is null or the calling code cannot share objects

    @return 0 if the object is marked, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_share_object(QoreObject* obj, bool checked, ExceptionSink* xsink);

//! Returns true if the object is marked as shared by every Program of the process
/** As SandboxManager::isSharedObject()

    @param obj the object to check; null gives false

    @since %Qore 3.0
*/
DLLEXPORT bool qore_object_is_shared(const QoreObject* obj);

//! Raises \c SHARED-OBJECT-ERROR if the calling code is restricted and the object is shared by every Program
/** As SandboxManager::checkSharedObjectChange(): a C++ method of a builtin class that changes the private data of a
    shared object on behalf of its caller calls it before it changes anything.  It decides by the calling code only,
    also in an update scope (see qore_update_shared_object()), and fails closed: the change is refused if the sandbox
    that governs the code cannot be resolved.

    @param obj the object that the caller changes; nothing is checked for null
    @param what what is changed, for the exception (ex: \c "set the base path")
    @param xsink for the exception

    @return 0 if the change is allowed, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_check_shared_object_change(const QoreObject* obj, const char* what, ExceptionSink* xsink);

//! Raises \c SHARED-OBJECT-ERROR if the calling code is restricted and the object is shared by every Program, except
//! for code of the object's Program in an update scope for it
/** As qore_check_shared_object_change(), for a C++ method of a builtin class that both its callers and the class's
    own code that runs in an update scope for the object (qore_update_shared_object()) call: a change in such a scope,
    by the code of the Program that opened it, is allowed, as a member write there is (no restricted code may have been
    entered since the scope opened, so code that the scope's code called for restricted code is still refused).  Any
    other restricted caller is refused.  It fails closed: the change is refused if the sandbox that governs the code
    cannot be resolved.

    @param obj the object that the caller changes; nothing is checked for null
    @param what what is changed, for the exception (ex: \c "process an event of")
    @param xsink for the exception

    @return 0 if the change is allowed, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_check_shared_object_update(const QoreObject* obj, const char* what, ExceptionSink* xsink);

//! Raises \c SHARED-OBJECT-ERROR if restricted code gives a shared object code to run while the object is changed
/** As SandboxManager::checkSharedObjectCallback(): for a C++ method that runs code that its caller gives while it
    holds the object's state (such as a lock), code that is restricted or acts for restricted code can only give a
    closure that a method of a class that trusted code declared created.  Nothing is checked for an object that is not
    shared or a caller that is not restricted; fails closed.

    @param obj the object that the caller changes; nothing is checked for null
    @param callback the code that the caller gives; where the callback is checked (a shared object and a restricted
    caller), null is refused as code that is not a closure of a trusted class; otherwise 0 is returned for null too,
    so the caller still handles a null callback itself
    @param what what is done, for the exception (ex: \c "run code locked")
    @param xsink for the exception

    @return 0 if the callback may run, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_check_shared_object_callback(const QoreObject* obj, const ResolvedCallReferenceNode* callback,
        const char* what, ExceptionSink* xsink);

//! The C++ update of a shared object that qore_update_shared_object() runs in an update scope
/** @param obj the object given to qore_update_shared_object()
    @param arg the argument given to qore_update_shared_object()
    @param xsink for exceptions

    @return the value that qore_update_shared_object() returns; it is returned as it is, also with an exception
*/
typedef QoreValue (*q_shared_object_update_t)(QoreObject* obj, void* arg, ExceptionSink* xsink);

//! Runs a C++ update of a shared object in an update scope for it, such as a cache that the object builds on first use
/** The C++ counterpart of SandboxManager::updateSharedObject(): \a update runs in an update scope for the object,
    as the code of the scope's Program (the thread enters that Program for the update, as a closure of a class of the
    object runs in its own Program), so that:
    - the update may share objects (qore_caller_can_share_objects()): an object that it creates and caches in the
      shared object can be marked with qore_share_object()
    - code of the scope's Program that the update calls, such as a closure of the object's class, can change the
      object's members

    The scope is allowed for a restricted caller with no open scope, so that a builtin method of a shared object can
    build its state on first use in a call for restricted code, as a closure of a trusted class can.  The update must
    compute the new state from the object itself, never from data that its caller gives.

    The checks of SandboxManager::updateSharedObject() that do not concern a closure apply:
    - \a obj must be shared
    - the scope's Program is the object's Program (see QoreObject::getProgram()), which must not be restricted; for an
      object that has no Program (an object of a builtin class that C++ code created), the Program of the calling
      code, if the calling code may share objects (qore_caller_can_share_objects()) and that Program is not
      restricted; else the scope is refused (fails closed)
    - code that restricted code called in an open update scope cannot open a scope

    The update changes the object's private data directly; qore_check_shared_object_change() decides by the calling
    code only and refuses a restricted caller also in the scope.  Code that the update calls is subject to the normal
    rules, as code that a closure calls in an update scope: code that runs in a restricted Program (a callback of a
    restricted caller, a method of a class of a restricted Program), and any code that it calls, acts for restricted
    code, so it cannot change the object, open another update scope or share objects.  Code that runs in a Program
    that is not restricted is the scope's code, whoever supplied it: a closure or method reference of a trusted
    class, or a reference to a builtin function or method, that the caller gives runs with the rights of the scope,
    and a name that the caller gives resolves in the scope's Program.  The update therefore never calls code, or
    resolves names, that its caller supplied; the restrictions of SandboxManager::updateSharedObject() on its
    closure (created by a class of the object in the calling code, run once) have no counterpart here, as the update
    is the module's own C++ code.  Use it for the objects of the module's own classes.  The scope ends on every path
    out of this function; a thread that the update starts does not inherit it.

    @param obj the shared object to update
    @param update the update to run
    @param arg the argument given to \a update
    @param xsink raises \c SHARED-OBJECT-ERROR if the scope cannot be opened (and \a update is not run); a C++
    exception that \a update throws is raised here as an exception (\c OUT-OF-MEMORY for \c std::bad_alloc, else
    \c SHARED-OBJECT-ERROR)

    @return the value that \a update returns, or no value if the scope could not be opened

    @par Example:
    @code{.cpp}
static QoreValue build_cache(QoreObject* obj, void* arg, ExceptionSink* xsink) {
    static_cast<MyRegistry*>(arg)->buildCache();
    return QoreValue();
}

// a builtin method that builds the cache on first use, also in a call for restricted code
if (!priv->hasCache()) {
    if (qore_object_is_shared(self)) {
        qore_update_shared_object(self, build_cache, priv, xsink);
    } else {
        priv->buildCache();
    }
}
    @endcode

    @since %Qore 3.0
*/
DLLEXPORT QoreValue qore_update_shared_object(QoreObject* obj, q_shared_object_update_t update, void* arg,
        ExceptionSink* xsink);

//! The kinds of changes of an object that a process-wide registration accepted (qore#7882)
/** See qore_check_registered_object_change()
*/
enum QoreRegisteredChangeKind : int {
    //! a change of the object's data: the new values must be plain data, or objects that are registered too
    QRCK_DATA = 0,
    //! a change that adds, replaces or removes an object, code or a callback that the object uses: each value must be
    //! an object that is registered too; a change with no value (a removal) is refused to governed code
    QRCK_ATTACH = 1,
};

//! Returns true if a process-wide registration accepted the object (qore#7882)
/** The registration checks (qore_check_process_wide_registration_of()) mark every object of the graph of the values
    registered: for code that a trusted (governed) sandbox governs once the value check has passed, for code that no
    sandbox governs with no check.  The mark is never cleared; it is not the shared-object mark
    (qore_object_is_shared()), which trusted code sets for an object of its own.  An object that code that no sandbox
    governs adds to a registered object is marked too.

    @param obj the object, or nullptr (false)

    @since %Qore 3.0
*/
DLLEXPORT bool qore_object_is_registered(const QoreObject* obj);

//! Refuses a change of an object that a process-wide registration accepted that would bring a sandbox to every user
//! of the registry (qore#7882)
/** For the methods of a builtin class whose objects can be registered that change the object's data or what it uses
    (its children, code or callbacks): called first, before the method changes anything.  For an object that is not
    registered it returns 0 at the cost of one atomic load.  For a registered object:
    - code that no sandbox governs: allowed; what it attaches is marked as registered when the method stores it in a
      member of the object (QoreObject::setMemberValue() and its relatives), which mark the whole graph of the value
      before they store it; a method that keeps an attached object only in its private data marks it with
      qore_registered_object_mark_store() before it stores it
    - code that a sandbox without an isolation domain governs, trusted (governed) or restricted: for \c QRCK_DATA, the values must be
      plain data (also in lists and hashes) or objects that are registered too; for \c QRCK_ATTACH, each value must
      be an object that is registered too, and a change with no value is refused: such code registers a new value
      instead, which the registration checks in full.  A registered object passes only if it also passes the tests
      that the registration check makes of an object itself (no sandbox provenance, no code of a sandboxed Program):
      a graph that the host registered can hold an object that governed code created
    - code under an isolation domain: refused; restricted code is refused a change of an object that is also shared
      (\c SHARED-OBJECT-ERROR, the shared-object rule)

    For code that a sandbox governs, an object value of the change whose contents a marking walk left to be read (one
    that failed, or that still runs) is read first, with a walk that the caller's sandbox limits stop; the change is
    refused if that walk cannot finish.  The object \a obj itself is not read in that case: the change is judged by
    the rules above, as for any registered object.  Call it first, with no lock held that such a walk can wait for
    (it waits for the locks of the objects that it reads).

    It fails closed: a change is refused if the governing sandbox cannot be resolved.  An update scope
    (qore_update_shared_object()) is only for a shared object: a registered object that is not shared gets none, and
    its changes by code that a sandbox governs are checked as above.

    @param obj the object that the method changes
    @param kind the kind of the change
    @param values the new values, or nullptr if \a count is 0
    @param count the number of values
    @param what what the caller tried to do, for the exception, phrased for an object (ex: \c "add an appender to")
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the change is refused

    @return 0 if the change is allowed, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_check_registered_object_change(const QoreObject* obj, QoreRegisteredChangeKind kind,
        const QoreValue* values, size_t count, const char* what, ExceptionSink* xsink);

//! Marks what a getter of a registered object hands out, if the registration walk does not reach it (qore#7882)
/** For a builtin getter that hands out a child of \a parent that the private-data visitor of the class does not give
    (a value built after the registration, for example): if \a parent is registered, the whole graph of \a child is
    marked as registered, each object before what it holds is read; if it cannot be marked in full,
    \c SANDBOX-REGISTRATION-ERROR is raised, and the getter must not hand the value out (fails closed: the objects
    marked stay marked).  Nothing is done otherwise.  For code that a sandbox governs, the walk stops at the limits of
    its sandbox.

    The walk waits for the locks of the objects that it reads, calls the private-data visitors of their classes,
    reads the values that closures captured, and can release the last reference of an object (which runs its
    destructor): call it with no lock held that such code can wait for (not with the lock of the storage that holds
    the value).  What a builtin class stores in its private data is marked before it is stored, with
    qore_registered_object_mark_store().

    @param parent the object whose getter hands out \a child
    @param child the value handed out
    @param xsink for the exception, and for the exceptions of destructors that the release of temporary references
    runs (must not be nullptr)

    @return 0 if the value can be handed out (or \a parent is not registered), -1 with an exception raised if not:
    the getter must not hand the value out

    @since %Qore 3.0
*/
DLLEXPORT int qore_registered_object_hand_out(const QoreObject* parent, const QoreValue child,
        ExceptionSink* xsink);

//! Marks the whole graph of a value that a builtin class is about to store in the private data of a registered
//! object, before it stores it (qore#7882)
/** For a member write gate (QoreClass::setMemberWriteGate()) or member accessor
    (QoreClass::addBuiltinMemberWithAccessors()) that stores the value in its private data, or a method that keeps a
    value that it is given only in its private data: called once the class has decided to store \a value, before it
    takes the lock of its storage.  If \a parent is registered, the whole graph of \a value is marked as registered,
    each object before what it holds is read, so that every object that the storage holds once the value is stored is
    marked; the class stores the value only if this returns 0.  If the graph cannot be marked in full (the thread holds
    the lock of an object of the value itself, the private data of an object cannot be read now, an allocation
    failure, a cancellation or an interrupt of the thread), \c SANDBOX-REGISTRATION-ERROR is raised and -1 returned:
    the class must not store the value (the objects marked stay marked).  For code that a sandbox governs, the value is
    checked instead of marked (see below).  Nothing is done if \a parent is not registered.

    The walk waits for the locks of the objects that it reads, calls the private-data visitors of their classes, and
    can release the last reference of an object (which runs its destructor): call it with no lock held that such code
    can wait for (not with the lock of the storage), so that it never runs with the storage locked.  The core marks
    nothing for a gate or an accessor, so that a value that it rejects or does not store is not marked.  The only
    objects that can be marked for a store that is not made are those of a store that fails after this call (an
    exception of the store itself).

    A registration can accept \a parent between this call and the store, and read the private data (with its
    visitor) before the value is stored: the class then checks again under the lock of its storage.  The contract:
    @code{.cpp}
for (;;) {
    bool was_registered = qore_object_is_registered(self);
    if (qore_registered_object_mark_store(self, value, xsink)) {
        return;     // the value is not stored
    }
    std::lock_guard<std::mutex> lock(storage_mutex);    // the lock that the visitor of the class takes too
    if (!was_registered && qore_object_is_registered(self)) {
        continue;   // registered meanwhile: the lock is released, and the value marked
    }
    // store the value
    break;
}
    @endcode
    Once \a parent is registered, it stays registered, so the loop runs at most twice.  For code that a sandbox
    governs (trusted or restricted code; code under an isolation domain, and restricted code for an object that is
    also shared, are refused), the value is not marked: once \a parent is registered, the new value is checked with
    the rule for the data of a registered object (plain data, or objects that are registered too; see
    qore_check_registered_object_change() with \c QRCK_DATA), and
    \c SANDBOX-REGISTRATION-ERROR is raised if it does not pass.  So a value that governed code stores in an object
    registered meanwhile is checked with the rule for the new values of a change of a registered object, also when it
    was checked while \a parent was not registered yet: a registration that governed code makes is final only because
    every change of governed code to what it registered is checked.  What the store replaces is not checked (a
    replaced value left the registered graph before the registration, as for a store made before it).

    The scope of the contract, for modules that keep Qore values in a foreign runtime (such as \c jni):
    - it covers only the values that the module itself stores (through its gates, accessors and methods) or hands out
      (qore_registered_object_hand_out()); a value that the foreign runtime changes on its own (Java code that sets a
      field) is outside it, as no Qore code or lock sees the change
    - the check under the lock is made against the lock that the class's own private-data visitor takes to read the
      storage; a class with no visitor, whose stored values the registration walks never read, needs no check under a
      lock, as long as every getter that hands a stored value out marks it with qore_registered_object_hand_out()
      first; with no lock shared with the foreign side, the class makes the second qore_object_is_registered() test
      after its store, and calls this function again (on the stored value) if the object was registered meanwhile; if
      that call fails, the value is in a registered object unmarked: the class removes it again (restoring what the
      storage held before) and raises the exception; a class that cannot remove it must hand out every stored value
      through qore_registered_object_hand_out(), which marks or refuses it
    - a static store (a static accessor, which gets a class and no object) has no registered owner: nothing is marked
      for it, and the value is outside the registered graphs, as the public static members of classes are (qore#7938);
      a registered object that hands such a value out marks it with qore_registered_object_hand_out()

    @param parent the object whose private data will store \a value
    @param value the value to store
    @param xsink for the exception, and for the exceptions of destructors that the release of temporary references
    runs

    @return 0 if the value can be stored (or \a parent is not registered), -1 with an exception raised if not

    @since %Qore 3.0
*/
DLLEXPORT int qore_registered_object_mark_store(const QoreObject* parent, const QoreValue value,
        ExceptionSink* xsink);

//! Marks a process-wide singleton object of a module as a constant of the whole process (qore#6749, qore#7882)
/** For an object that a binary module creates once, with no Program, and gives to the code of every Program (such as
    the objects of the predefined logger levels): no code can give it a member, and the registered-object checks
    (qore_check_registered_object_change()) accept it as data that no code changes.  An object that a Program owns is
    not marked.  The mark is never cleared; set it before the object is given to any code.

    @param obj the object

    @since %Qore 3.0
*/
DLLEXPORT void qore_mark_process_constant_object(QoreObject* obj);

//! defined if qore_object_is_registered(), qore_check_registered_object_change(),
//! qore_registered_object_hand_out(), qore_registered_object_mark_store() and qore_mark_process_constant_object() are
//! available
#define QORE_HAVE_REGISTERED_OBJECT_CHECK 1

//! Publishes a value to every Program of the process: registers it process-wide and freezes the objects of the given
//! classes that it reaches (qore#6945, qore#6947)
/** The C++ form of \c SandboxManager::freezePublishedObjects(); one walk of the value, which waits for no lock:
    - the registration: the value is registered process-wide as qore_check_process_wide_registration_of() registers
      it, with the same admission: code that no sandbox governs is admitted; code that a trusted (governed) sandbox
      governs is admitted for a value that records no sandbox (one created in \c SandboxManager::callDetached());
      restricted code, code that acts for it, and code under an isolation domain are refused, and so is code whose
      sandbox cannot be resolved (fails closed)
    - the freeze: every object of a selected class (its class or a base class, at any access level, has the class ID
      of one of \a classes)
      that the value reaches, through lists, hashes and the members of any object at every access level (also
      \c private:internal members), gets the shared mark (qore_share_object()): restricted code then cannot change,
      delete, copy or serialize it.  An object of any other class is registered, but not marked as shared.
      For code that a sandbox governs, references and weak references to lists and hashes are refused.  For code
      that no sandbox governs, a weak reference to a list or a hash is not followed, and a reference (an element, a
      member, or one that a closure captured, also nested) is followed to the local variable or object member that
      it designates (also through other references; a cycle of references ends the chain); it refuses the
      publication if it designates any other storage (for example a global, thread-local or static class
      variable) or if its chain is too long to be followed, and a variable whose lock another thread holds refuses
      it with \c SANDBOX-REGISTRATION-BUSY: the walk fails closed

    Before anything is marked, every object that the walk reaches is checked: an object that records the provenance of
    a sandbox (also an object of a library class that restricted code created), an object of a class that sandboxed
    code declared (or with such a base class), and code or a callback with origin restrictions are refused.  The walk
    takes the lock of an object only if it is free: a lock held refuses the publication with \c SANDBOX-REGISTRATION-BUSY
    (it can be made again); no Qore code, method, gate or iterator of the value is called.  The limits of the calling
    code's sandbox and the cancellation of the thread are checked every 4096 values.  The shared marks are set last,
    once everything succeeded: a refused publication marks nothing as shared (objects that its walk marked as
    registered stay registered; see \c SandboxManager::isRegisteredObject()).

    Trusted code that attaches a child to an object that it published must publish the child first, with the same
    classes, before it attaches it: the freeze is not applied to it automatically.

    @param value the value to publish
    @param classes the classes whose objects are frozen; identity is by class ID, so that a class of another Program
    with the same name and signature is not selected
    @param count the number of classes
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the publication is refused, \c SANDBOX-REGISTRATION-BUSY
    if a lock that another thread holds stopped it

    @return 0 if the value was published, -1 if an exception was raised (nothing was marked as shared)

    @since %Qore 3.0
*/
DLLEXPORT int qore_freeze_published_objects(const QoreValue value, const QoreClass** classes, size_t count,
        ExceptionSink* xsink);

//! defined if qore_freeze_published_objects() is available
#define QORE_HAVE_FREEZE_PUBLISHED_OBJECTS 1

//! Publishes a value as qore_freeze_published_objects() does, strictly if \a strict is true (qore#8992)
/** A strict publication is refused with \c SANDBOX-REGISTRATION-ERROR, before anything is marked as shared, if the
    value reaches an object that the publication does not freeze (one of an unselected class, and, in a governed
    publication, one of a selected class that the publishing sandbox did not create detached) and that is neither
    frozen (marked as shared) nor a constant of the process: a published value is shared by the code of every
    Program in the process, so an object that it reaches and that the publication does not freeze would be changeable
    by restricted code for every other caller.  The C++ form of \c SandboxManager::freezePublishedObjects() with its
    \c strict argument.

    @param value the value to publish
    @param classes the classes whose objects are frozen (see qore_freeze_published_objects())
    @param count the number of classes
    @param strict true for a strict publication
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the publication is refused, \c SANDBOX-REGISTRATION-BUSY
    if a lock that another thread holds stopped it

    @return 0 if the value was published, -1 if an exception was raised (nothing was marked as shared, unless the
    walk of the value's reach that a strict publication makes again once its shared marks are set found an object
    that is not frozen: the objects of the selected classes then stay shared)

    @since %Qore 3.0
*/
DLLEXPORT int qore_freeze_published_objects(const QoreValue value, const QoreClass** classes, size_t count,
        bool strict, ExceptionSink* xsink);

//! Checks that every object that a published value reaches is frozen (qore#8992)
/** The C++ form of \c SandboxManager::checkPublishedObjects(), for a registry that freezes the value that it
    publishes itself (with qore_share_object(QoreObject*, bool, ExceptionSink*) and \a checked false, for example,
    so that a refused value leaves no object that later checks stop at): the value is walked as a publication of the
    calling code walks it before its first mark, with the same refusals and limits, and an object that the walk reaches
    that is neither frozen (marked as shared) nor a constant of the process refuses it.  Waits for no lock.  An object
    below the root that passed such a check before is a leaf of the walk while no change of a member of a shared object
    and no weak reference to a list or a hash was made since (the change makes every record invalid), and one that is
    frozen but never passed a
    check is walked, its members at every access level; once the whole check has passed, every object that it visited
    is recorded as checked, and a refused check records nothing.  An object that trusted code shared with a vouch
    (qore_share_object(), \c SandboxManager::shareObject()) is read by the check of code that no sandbox governs
    without the members that the vouching class declares, and by the check of code that a sandbox governs with all of
    them.

    @param value the value to check
    @param xsink raises \c SANDBOX-REGISTRATION-ERROR if the value is refused, \c SANDBOX-REGISTRATION-BUSY if a lock
    that another thread holds stopped the check

    @return 0 if every object of the value is frozen, -1 if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT int qore_check_published_objects(const QoreValue value, ExceptionSink* xsink);

//! defined if the strict form of qore_freeze_published_objects() and qore_check_published_objects() are available
#define QORE_HAVE_STRICT_PUBLISHED_OBJECTS 1

#endif
