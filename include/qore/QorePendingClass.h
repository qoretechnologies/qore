/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePendingClass.h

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

#ifndef _QORE_QOREPENDINGCLASS_H
#define _QORE_QOREPENDINGCLASS_H

/** @file QorePendingClass.h
    Pending class types: run-time forward references to builtin classes that are not created yet (qore#7703)

    A binary module that creates builtin classes at run time (such as the jni module, which creates the Qore classes
    of Java classes on demand) can need the type of a class in a signature or a member declaration while that class
    is still being created by another thread or by an outer frame of the same thread, so that it cannot be completed
    now: waiting for it there can deadlock, and replacing its type with a looser one (\c object, \c auto) changes the
    signature.  A pending class is the type of the class that will be published under a namespace path given in
    advance.  Create one only for a class that cannot be completed now (ex: a class whose creation is in progress, on
    this or another thread: waiting for a class that another thread is building can deadlock too, as when thread 1
    builds \c A and needs \c B while thread 2 builds \c B and needs \c A); a class that can be completed is used with
    its own type.
    - qore_create_pending_class() creates a global pending class, for a class that lives until the module's cleanup
      (a class published in a namespace of no Program); qore_create_program_pending_class() creates one scoped to a
      Program, for a class that the module adds to a namespace of that Program; neither waits nor creates a class
    - QorePendingClass::getTypeInfo() returns its type (\c Class) or its or-nothing type (\c *Class), which can be used
      wherever a builtin class's type can: the parameter and return types of builtin functions, methods and static
      methods (QoreClass::addBuiltinVariant(), QoreClass::addBuiltinMethod(), ...), member and static variable types
      (QoreClass::addMember(), QoreClass::addBuiltinStaticVar(), ...), and the element and member types of compound
      types (qore_get_or_nothing_type(), qore_get_complex_list_type(), qore_get_complex_softlist_type(),
      qore_get_complex_hash_type(), qore_get_union_type(), qore_get_union_or_nothing_type())
    - QorePendingClass::checkBind() validates the class when the module stages its publication, before the class is
      published, and QorePendingClass::bind() binds the type to it in the module's commit, after the class is
      published; binding cannot fail once it was validated (see bind())

    The name and the path of the type (QoreTypeInfo names, signatures, the signature hashes of the classes that use
    it, AOT type identities) are those of the class from the start: \c object<Name> and \c object<path>, as for the
    type of a class created with that path.  So the path must be spelled exactly as the class's (QoreClass::getPath():
    the \a ns_path of its constructor), also in whether it starts with the \c "::" of the root namespace: the types
    of a pending class are named with its path, and a path spelled otherwise would name them otherwise than the
    class's own types.

    <b>A path is unique in its scope</b> (the global scope, or one Program) among the pending classes that can still
    be bound: creating a pending class is refused with \c PENDING-CLASS-ERROR while another pending class of the same
    scope with the same path (spelled the same way) is not bound and the module holds a reference to it; the check
    and the creation are atomic, so of two threads that create the same path at once, one gets the pending class and
    the other the exception.  The module uses the pending class that it has, also to bind it to a class built after
    an attempt that failed (see bind()).  The path is free again in its scope once that pending class is bound (a new
    pending class with the path can then be created, and bound to the same class), once the module has released its
    last reference to it (deref()), and, for a Program-scoped one, once its Program has released it (when it is
    deleted).  So a Program that is reloaded creates its pending classes again in the new Program, which is another
    scope, also while the module still holds those of the old one.

    <b>Before the type is bound</b>, no object of the class can exist, so:
    - the or-nothing type accepts no value (\c NOTHING, and \c NULL, which it converts to \c NOTHING) and refuses any
      other value; the type refuses every value; an object refused raises \c RUNTIME-TYPE-ERROR (or
      \c RUNTIME-OVERLOAD-ERROR, when the variant of a call with positional arguments is matched at run time and none
      matches) with a description that ends with <tt>class '<path>' is not available yet</tt>, unless the binding
      completed between the check and the description; another value is refused as by the type of the class
    - a variant whose parameter has the type matches no argument, and one whose parameter has the or-nothing type
      matches only no value; variant matching never waits for the class
    - when code is parsed against such a signature, the type is an unresolved class: an argument of another class
      type may match, the call is checked again at run time, and a method called on a value of the type is resolved at
      run time (with the \c non-existent-method-call warning, also with \c %%strict-types and \c %%require-types), as
      for a class that is not known when the code is parsed
    - the class that the type names (typeInfoGetUniqueReturnClass(), type_info_get_return_class()) is an internal
      placeholder class with the name and the path of the class and no methods, members or user data: code that maps
      the classes of types to its own classes must not take it for one of them (see getClass())

    <b>Once the type is bound</b>, it is the type of the class in every respect: it accepts, matches, converts and
    compares as the class's own type (QoreClass::getTypeInfo() and QoreClass::getOrNothingTypeInfo()), and
    qore_type_equal() and the other type comparisons find it equal to it.  A check of a value against the type costs
    what a check against the class's type costs: binding stores the class in the type with release semantics, and a
    check reads it with acquire semantics, as every check of a class type does.  The compound types made from it
    before it was bound (\c softlist<*Class>, <tt>*union<int, *Class></tt>, ...) are bound with it.

    <b>Lifetime</b>: the types of a pending class are the types of its placeholder class (QoreTypeInfo pointers are
    not reference-counted).
    - A global pending class and its types are kept until library cleanup, also if it is never bound; it must be bound
      only to a class that lives until the module's cleanup, which it uses without a reference (a builtin class that
      is not a class of a Program).
    - The placeholder of a Program-scoped pending class is a declaration of the Program, as the classes that a module
      adds to a namespace of a Program at run time are: the Program keeps it until its own declarations and code are
      released (when the Program is deleted); a declaration of the Program that survives its deletion (referenced by a
      value or by another Program) keeps it, as it keeps the declarations whose types it names; and the compound types
      made from its types are orphaned and its types and memory freed as those of any declaration of a Program.  It
      can be bound only to a class of the same Program: checkBind() accepts one created for the Program
      (QoreBuiltinClass(QoreProgram*, ...)) before its publication, and bind() requires it published in a namespace
      of the Program (which makes it a mortal declaration of the Program).  The class bound is used through the types
      as when its own types are used: when it is retired, the types and the compound types that copied their specs
      are orphaned from it with the derived types that name it.  Once the Program has released the pending class
      (when it is deleted), checkBind() refuses it, bind() does nothing and getProgram() returns nullptr.
    - The QorePendingClass object is reference-counted (ref(), deref()); it can be released after library cleanup,
      but no other function can be called then.

    Thread safety: every function can be called by any thread; bind() can run while other threads check values
    against the type, match variants that use it, make compound types from it or read isBound() and getClass().

    @see the feature macro \c _QORE_HAS_PENDING_CLASS_TYPE

    @since %Qore 3.0
*/

#include <qore/common.h>

class QoreClass;
class QoreTypeInfo;
class QoreProgram;
class ExceptionSink;
class qore_pending_class_private;

//! defined if the pending class type API (qore#7703) is available
/** @see QorePendingClass, qore_create_pending_class(), qore_create_program_pending_class()

    @since %Qore 3.0
*/
#define _QORE_HAS_PENDING_CLASS_TYPE 1

//! A run-time forward reference to the builtin class that will be published under a namespace path (qore#7703)
/** Created with qore_create_pending_class() or qore_create_program_pending_class() with a reference count of 1, and
    released with deref(); see QorePendingClass.h for the semantics of its types before and after they are bound

    @since %Qore 3.0
*/
class QorePendingClass {
public:
    //! Returns the type of the class (\c Class), or its or-nothing type (\c *Class)
    /** The types are the same objects for the whole life of the pending class, before and after it is bound

        @param or_nothing true for the or-nothing type (\c *Class), which also accepts no value

        @return the type, never nullptr
    */
    DLLEXPORT const QoreTypeInfo* getTypeInfo(bool or_nothing = false) const;

    //! Validates the class that the pending class is to be bound to, as the class is now; raises an exception if it
    //! cannot be bound
    /** As checkBind(const QoreClass*, ExceptionSink*, bool) with \a will_be_global false
    */
    DLLEXPORT int checkBind(const QoreClass* cls, ExceptionSink* xsink) const;

    //! Validates the class that the pending class is to be bound to, as the class will be once it is published; raises
    //! an exception if it cannot be bound
    /** Called by the module when it stages the publication of \a cls, before its commit (and so before the class is
        published), so that bind() cannot fail in the commit.  Validates that:
        - \a cls is a builtin class (QoreBuiltinClass or a module's QoreClass) whose type is a plain class type (not
          created with a custom type from AbstractQoreClassTypeInfoHelper)
        - its path (QoreClass::getPath()) and name are those of the pending class
        - for a global pending class: \a cls is not a class of a Program: not in a namespace of a Program, and not
          created for one (QoreBuiltinClass(QoreProgram*, ...)) unless added since to a namespace of no Program,
          which clears its Program; or, with \a will_be_global, a class created for a Program that the module will
          add to a namespace of no Program before it calls bind() (as the jni module publishes its global classes)
        - for a Program-scoped one: \a will_be_global is false, \a cls is a class of the same Program (created for
          it, or in a namespace of it), and the Program has not released the pending class (it is not deleted)
        - the pending class is not bound to another class (binding it to the same class again is valid and has no
          effect)

        For a Program-scoped pending class, it also makes the records that bind() makes (so that bind() allocates
        nothing); they are harmless if bind() does not follow (the class is then retired instead of freed when it is
        released).

        @param cls the class
        @param xsink if an error occurs, the Qore-language exception \c PENDING-CLASS-ERROR is raised here
        @param will_be_global true if \a cls (a class created for a Program) will be published in a namespace of no
        Program before bind() is called; only for a global pending class

        @return 0 if \a cls can be bound, -1 if an exception was raised

        @note does not check that \a cls is complete: the module binds it when it publishes it
    */
    DLLEXPORT int checkBind(const QoreClass* cls, ExceptionSink* xsink, bool will_be_global) const;

    //! Binds the pending class to the class it names; from then on its types are the types of \a cls
    /** Called by the module when it publishes \a cls (its commit), after it has added the class to its namespace and
        before other code can create an object of it.  It must follow a successful checkBind() for the same class,
        with the class published in the way checkBind() was told (a class created for a Program added to a namespace
        of no Program if \a will_be_global was given, to a namespace of the pending class's Program for a
        Program-scoped one); it then cannot fail, allocates nothing and raises nothing.  A Program-scoped pending class
        that its Program has released since (the Program is deleted) is not bound: bind() returns 0 and does nothing.
        It makes the checks of
        checkBind() again, as the class is now, so that a call that does not follow that contract (no checkBind(), a
        class published otherwise, or a pending class bound to two classes by two threads at once) is refused with
        an exception and changes nothing; a debug build also asserts the scope of the class once the checks pass.

        Once it returns 0, the types of the pending class, and every compound type made from them, behave as the types
        of \a cls for every thread: the binding is published with release semantics and read with acquire semantics.

        A pending class that is not bound can be bound to any class that passes the checks, also to a class built
        after another class with its path passed checkBind() and was then discarded without being published (the
        module failed to build it): checkBind() changes nothing that a later binding depends on (for a
        Program-scoped pending class, the class it validated is only retired instead of freed when it is released).

        Locks: it takes the lock of the compound types and then the lock of the registry of the pending classes, which
        no type check takes, and no other lock: not the locks of the namespaces or of the Programs.  No code of the
        library holds either lock while it calls module code.  So bind() may be called with module locks held (the
        jni module calls it with its class map lock held, in the section that publishes the class).

        @param cls the class
        @param xsink if an error occurs, the Qore-language exception \c PENDING-CLASS-ERROR is raised here

        @return 0 if the pending class is bound to \a cls (also if it was bound to it already), -1 if an exception was
        raised (nothing is changed then)
    */
    DLLEXPORT int bind(QoreClass* cls, ExceptionSink* xsink);

    //! Returns true if the pending class is bound (acquire semantics)
    DLLEXPORT bool isBound() const;

    //! Returns the class that the pending class is bound to, or nullptr if it is not bound yet (acquire semantics)
    /** The class returned is the one that the type of the class bound names (the original class of a copy)
    */
    DLLEXPORT const QoreClass* getClass() const;

    //! Returns the Program that the pending class is scoped to, or nullptr for a global pending class
    /** Returns nullptr also once the Program has released the pending class (the Program is deleted): the pointer is
        valid only while the Program lives
    */
    DLLEXPORT QoreProgram* getProgram() const;

    //! Returns the namespace path of the class, as given when the pending class was created
    DLLEXPORT const char* getPath() const;

    //! Returns the name of the class: the last element of its path
    DLLEXPORT const char* getName() const;

    //! Takes a reference to the pending class
    DLLEXPORT void ref() const;

    //! Releases a reference to the pending class; the object is deleted when its last reference is released
    /** The types of a global pending class are kept until library cleanup; those of a Program-scoped one are kept as
        described in QorePendingClass.h.  When the module releases its last reference to a pending class that is not
        bound, its path is free again in its scope (see QorePendingClass.h).

        It can be called for a Program-scoped pending class after its Program is deleted (it does not read the
        Program, which released its own reference to the pending class when it was deleted), and after library
        cleanup.  Releasing one of the last two references takes the lock of the registry of the pending classes (see
        qore_create_pending_class()); releasing the last one also releases the placeholder class, which can retire it
        (the locks of the retirement of the types).
    */
    DLLEXPORT void deref();

private:
    //! private implementation
    qore_pending_class_private* priv;

    //! created by the private implementation
    QorePendingClass(qore_pending_class_private* p) : priv(p) {
    }

    //! deleted by the private implementation with its last reference
    ~QorePendingClass() = default;

    QorePendingClass(const QorePendingClass&) = delete;
    QorePendingClass& operator=(const QorePendingClass&) = delete;

    friend class qore_pending_class_private;
};

//! Creates a global pending class: a forward reference to the builtin class that will be published under \a path
/** Creating a pending class never waits and never creates the class it names; see QorePendingClass.h.  Its types are
    kept until library cleanup: use it for a class that lives until the module's cleanup (a class of no Program).

    The path must be unique in the global scope: the creation is refused while another global pending class with the
    same path is not bound and the module holds a reference to it (see QorePendingClass.h).

    Locks: it takes the lock of the registry of the pending classes and, while it creates the placeholder class whose
    types are the types of the pending class, the lock of the sequence of the class IDs (and, in a debug build, the
    locks of the debug registries of the live types and declarations), one at a time; a Program-scoped pending class
    (qore_create_program_pending_class()) also takes the lock of the compound types, as bind() does.  They rank at
    the bottom of the library's lock order (the leaf locks and the locks taken under them: the registry's lock is
    taken under the lock of the compound types), and their holders never call module code; a creation that
    succeeds takes no namespace or Program lock, does not wait for another thread otherwise, and calls no module code.
    So a module may call it with its own locks held (for example the lock of its class map, when it detects a cycle in
    the creation of its classes).  A creation that is refused raises \c PENDING-CLASS-ERROR after it has released the
    registry's lock, and raising an exception, as every exception raised in \a xsink does, takes the internal lock of
    each Program with a frame on the call stack of the calling thread, one at a time, for the statement IDs of the
    call stack of the exception.  A creation that fails because
    of library cleanup or the deletion of the Program that runs at the same time, or because memory is exhausted,
    releases the placeholder class that it made, which takes the locks of the retirement of the types.

    @param path the namespace path of the class, exactly as the class will be created with it (the \a ns_path argument
    of the QoreClass and QoreBuiltinClass constructors, for example \c "Jni::java::util::Map"), which its types are
    named with; the name of the class is its last element
    @param xsink if an error occurs, the Qore-language exception \c PENDING-CLASS-ERROR is raised here (\a path is
    missing, empty or ends with \c "::", another global pending class with \a path is not bound and the module holds
    a reference to it, or library cleanup has started)

    @return the pending class with a reference count of 1, which the caller releases with QorePendingClass::deref(),
    or nullptr if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT QorePendingClass* qore_create_pending_class(const char* path, ExceptionSink* xsink);

//! Creates a pending class scoped to a Program, for a class that the module adds to a namespace of \a pgm
/** As qore_create_pending_class(), for a class of \a pgm: the pending class can be bound only to a class of
    \a pgm, its path needs to be unique only among the pending classes of \a pgm (the creation is refused while
    another pending class of \a pgm with the same path is not bound and the module holds a reference to it; a global
    pending class or one of another Program with the path does not count), and its placeholder class and types are
    released with the declarations of \a pgm (see QorePendingClass.h); a Program that is reloaded creates new pending
    classes for the paths of its classes, in the new Program.  Its types must be used only in the declarations of the
    classes of \a pgm (and of the Programs that are deleted before it).  It takes the locks that
    qore_create_pending_class() describes.

    @param pgm the Program
    @param path as for qore_create_pending_class()
    @param xsink if an error occurs, the Qore-language exception \c PENDING-CLASS-ERROR is raised here (no Program,
    \a path is missing, empty or ends with \c "::", another pending class of \a pgm with \a path is not bound and the
    module holds a reference to it, or \a pgm is being deleted)

    @return the pending class with a reference count of 1, which the caller releases with QorePendingClass::deref(),
    or nullptr if an exception was raised

    @since %Qore 3.0
*/
DLLEXPORT QorePendingClass* qore_create_program_pending_class(QoreProgram* pgm, const char* path,
        ExceptionSink* xsink);

#endif // _QORE_QOREPENDINGCLASS_H
