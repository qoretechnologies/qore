/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  AbstractPrivateData.h

  abstract class for private data in objects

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

#ifndef _QORE_ABSTRACTPRIVATEDATA_H

#define _QORE_ABSTRACTPRIVATEDATA_H

#include <qore/QoreReferenceCounter.h>

class QoreValue;
class RObject;
class RSetHelper;

//! defined when AbstractScannablePrivateData and QorePrivateDataScanner are available
#define _QORE_HAS_SCANNABLE_PRIVATE_DATA 1

//! defined when AbstractDestructorPrivateData is available
#define _QORE_HAS_DESTRUCTOR_PRIVATE_DATA 1

//! the base class for all data to be used as private data of Qore objects
/** C++ constructor code for Qore classes must set private data of the class
    against the class ID using QoreObject::setPrivate()
 */
class AbstractPrivateData : public QoreReferenceCounter {
protected:
    //! as these objects are reference counted, the destructor should be called only when the reference count = 0 and not manually
    DLLLOCAL virtual ~AbstractPrivateData() {}

public:
    //! increments the reference count of the object
    DLLLOCAL void ref() const {
        ROreference();
    }

    //! decrements the reference count of the object
    /**
        @param xsink any Qore-language exception information is stored here
    */
    DLLLOCAL virtual void deref([[maybe_unused]] ExceptionSink* xsink) {
        if (ROdereference())
            delete this;
    }

    //! decrements the reference count of the object without the possibility of throwing a Qore-language exception
    DLLLOCAL virtual void deref() {
        if (ROdereference())
            delete this;
    }
};

//! An interface for private data that relies on the destructor of its class
/** The destructor of a class is not run for an object whose constructor or \c copy() failed (that of a class derived
    from it, for example), nor for one that could not be deserialized, and the call of a destructor can be refused.
    The private data of such an object is released with the object like any other, but nothing tells it that the object
    is gone.  Private data that needs to know, because the destructor releases what it holds, or takes over references
    that the members of the object hold, inherits this class beside AbstractPrivateData.

    The class keeps the layout of AbstractPrivateData, which has no virtual function for this, so that modules built
    against an earlier version of this header can still be used.

    @since %Qore 3.0
*/
class DLLEXPORT AbstractDestructorPrivateData {
public:
    //! Called once when the object is deleted without the destructor of the class
    /** The object is marked as deleted, so its methods cannot be called, and its members still have their values: they
        are released after the private data.  The private data of its other classes can have been released already.  No
        lock is held.  The object holds a reference to the private data during the call; other code can hold more, and
        can be running a method of the class in another thread.  A cancellation of the thread and a program interrupt
        are held back until it returns, as in the destructor of a builtin class; a sandbox limit only for the time and
        the memory that all cleanups of the sandboxed call share.

        It is also called if the destructor of the class was called and could not be entered, which raises an exception.
        It is not called if the destructor was run, which takes the private data from the object.  Private data that
        several objects share is told once for each of them that is deleted without its destructor.  It is called at
        every deletion for a class set up with QoreClass::setReleasePrivateDataAfterDestructors(), which has no
        destructor.

        Other code can delete an object while it is constructed or copied.  Private data that is given to it afterwards
        is told by QoreObject::setPrivate(): the members were released with the object then, but the constructor still
        holds what it gave to them.  A constructor that hands references over to members therefore keeps references of
        its own until QoreObject::setPrivate() has returned.

        @param xsink for the exceptions of the values that are released; it has no exception at the start, also if the
        object is deleted because of one, whose place at the head of the chain it keeps
    */
    virtual void objectReleased(ExceptionSink* xsink) = 0;

protected:
    virtual ~AbstractDestructorPrivateData();
};

//! Reports the values that private data holds in C++ containers to the garbage collector
/** The garbage collector passes an object of this class to AbstractScannablePrivateData::scanValues(), which calls
    scan() for each value it holds.

    @see AbstractScannablePrivateData

    @since %Qore 3.0
*/
class QorePrivateDataScanner {
public:
    //! Reports a value held by the private data
    /** A value that cannot be part of a cycle (see AbstractScannablePrivateData::needsScan()) is ignored, so it can be
        reported or skipped.

        @param value the value; it must remain referenced by the private data until scanValues() returns

        @return true if the scan must end: AbstractScannablePrivateData::scanValues() must then return true at once
    */
    DLLEXPORT bool scan(const QoreValue& value);

    //! Reports that the values cannot be reported because another thread holds the container's lock
    /** AbstractScannablePrivateData::scanValues() calls this when it finds its container's lock held, and returns
        false: the scan cannot see the values, so the collector scans the object again at its next dereference, once
        the thread holding the lock has released it.  Without it, a cycle that only the container's values close can
        be missed for good.

        @since %Qore 3.0
    */
    DLLEXPORT void contended();

private:
    friend class qore_object_private;

    RObject& obj;
    RSetHelper& rsh;

    DLLLOCAL QorePrivateDataScanner(RObject& obj, RSetHelper& rsh) : obj(obj), rsh(rsh) {
    }

    DLLLOCAL QorePrivateDataScanner(const QorePrivateDataScanner&) = delete;
    DLLLOCAL QorePrivateDataScanner& operator=(const QorePrivateDataScanner&) = delete;
};

//! The base class for private data that holds Qore values in C++ containers
/** The garbage collector only sees the members of an object; a value that the object's private data holds in a C++
    container is invisible to it, so a cycle through that value is never collected.  Private data that holds values
    that can be part of a cycle - objects, closures, references, and lists and hashes containing them (see
    needsScan()) - derives from this class and reports them to the collector with scanValues().  This is Pattern B
    for modules in design/dgc.md; a single reference to another object is better held as an internal member of the
    object (Pattern A).

    The collector only calls scanValues() for the private data of an object while the object has registered it with
    QoreObject::addPrivateDataScan(); the private data does this when it starts holding a value that needs a scan,
    and calls QoreObject::removePrivateDataScan() when it stops.  It must also mark each change that the collector
    cannot see:
    - QoreObject::privateDataValueStored() for each value that needs a scan, after it is stored and while it is
      still referenced: no scan follows the new edge, so the recursive sets that it changes must not trust their
      reference counts until one has
    - QoreObject::privateDataValuesRemoved() before a value that needs a scan can be released or handed out with
      the container's own reference: the recursive set of the object counted that reference as internal

    The registration and the marks are made under the container's own lock, in the same critical section as the
    change that requires them, as scanValues() reads the container under that lock.

    Each value must be reported by one object only: the collector counts each report as a reference, so a value
    reported by two objects but referenced once looks to it as if no reference to it were held from outside, and it
    can be deleted while still in use.  Private data whose containers are shared with other private data (copy on
    write, for example) must make sure that only one of them reports a shared value, or give each its own reference
    by copying the container.

    The class keeps the layout of AbstractPrivateData, which has no virtual function for this, so that modules
    built against an earlier version of this header can still be used.

    @since %Qore 3.0
*/
class AbstractScannablePrivateData : public AbstractPrivateData {
public:
    //! Reports the values that can be part of a cycle to the collector
    /** Called with the scan's locks held, so it must not block, raise an exception, or call Qore code or the code of
        any other language:
        - it tries the container's lock, and if the lock is held it calls QorePrivateDataScanner::contended() and
          returns false at once: blocking can deadlock, and the collector scans the object again later, once the
          lock has been released
        - it calls QorePrivateDataScanner::scan() for each value and returns true at once if that call does
        - it does not release a reference: the last reference to a value would run its destructor in the scan

        @param scanner reports each value to the collector

        @return true if the scan must end, false if it continues
    */
    DLLLOCAL virtual bool scanValues(QorePrivateDataScanner& scanner) = 0;

    //! Returns true if the value can be part of a cycle and must be reported by scanValues()
    /** These are objects, closures and references, and lists and hashes that contain them; a value assigned as an
        opaque reference ('@=') is not followed by the collector.
    */
    DLLEXPORT static bool needsScan(const QoreValue& value);
};

class QoreClass;
class QoreListNode;

//! Returns the Qore values that the private data of an object of a class holds, for the value-aware registration
//! checks (qore#7745)
/** Called with a reference to the private data, which the caller keeps while it runs; it takes the private data's own
    lock.

    A visitor that cannot wait for its lock (a lock that is held while Qore code runs, which a walk whose thread holds
    the lock of an object must not wait for) takes it with a try-lock, and calls
    qore_private_data_values_busy() before it returns nullptr for a lock that is held, so that the refusal says that
    the change can be made again once the lock is released (the visitor need not know which thread holds it: the
    refusal says that it can be the calling thread, which must release it first; qore#7882).

    @return a new list of the values (referenced; the caller releases the list), or nullptr if they cannot be read
    safely now (the current thread holds the lock, another thread holds it, an allocation failed): the object is then
    refused (fails closed)
*/
typedef QoreListNode* (*q_private_data_values_t)(AbstractPrivateData* pd);

//! Called by a private-data visitor (q_private_data_values_t) before it returns nullptr because its lock is held, so
//! that the refusal of the walk says that the change can be made again once the lock is released (qore#7882)
/** @since %Qore 3.0
*/
DLLEXPORT void qore_private_data_values_busy();

//! Declares that the private data of the objects of a builtin class holds no Qore objects, closures or call references
//! (scalar values only) (qore#7745)
/** The value-aware registration checks (qore_check_process_wide_registration_of()) refuse, for code that a sandbox
    governs, an object that holds private data of a builtin class unless the class declares this or registers a
    visitor (qore_class_set_private_data_visitor()), as they cannot walk such data: declare it only for a class whose
    private data type has been read and holds no Qore objects, closures or call references (scalar values only: plain
    strings, binary data and numbers, and C++ state), also not in an option or a cache, and no reference to another
    object (a stream's underlying stream, a transform's callback).  qpp declares it with the class flag
    \c noQoreValues.

    @since %Qore 3.0
*/
DLLEXPORT void qore_class_set_private_data_value_free(const QoreClass* cls);

//! Registers the function that gives the Qore values that the private data of the objects of a builtin class holds
//! (qore#7745)
/** The value-aware registration checks of code that no sandbox governs apply their tests to each value that it
    gives; see qore_class_set_private_data_value_free().  A visitor only makes the values readable for these checks:
    it does not make the class registrable.  For code that a sandbox governs, and for the walk that marks the objects
    of a registration, a class with a visitor has no rule (its objects are refused, and the values of its private
    data are not marked) unless it also declares qore_class_set_private_data_registrable().  qpp registers it with
    the class property \c values_visitor.

    @since %Qore 3.0
*/
DLLEXPORT void qore_class_set_private_data_visitor(const QoreClass* cls, q_private_data_values_t visitor);

//! Declares that an object that holds the private data of a builtin class with a visitor
//! (qore_class_set_private_data_visitor()) may be held by a registered object (qore#6948)
/** The registration checks of code that a sandbox governs then accept the objects of the class, checking the values
    that its visitor gives, and the walk that marks the objects of a registration marks the objects that they hold
    (qore#7882).  Declare it only for a class that has been reviewed for this: an object of the class is then shared
    by every %Program that reads the registry.  qpp declares it with the class flag \c registrable.

    @since %Qore 3.0
*/
DLLEXPORT void qore_class_set_private_data_registrable(const QoreClass* cls);

//! Declares that the private data of a builtin class with a visitor (qore_class_set_private_data_visitor()) is never
//! changed after the object is created: the class has no method that stores a value in it (qore#6948)
/** A class with a visitor that is not registrable (qore_class_set_private_data_registrable()) stores the values that
    its mutators are given without the check of a registered object, so the registration checks of code that no
    sandbox governs refuse an object of it that sandboxed code created, which could give it code after the
    registration.  An object of a class that declares this cannot be changed that way, so such an object is accepted,
    with the values that its visitor gives checked.  Declare it only for a class whose methods have been reviewed for
    this.  qpp declares it with the class flag \c immutable.

    @since %Qore 3.0
*/
DLLEXPORT void qore_class_set_private_data_immutable(const QoreClass* cls);

//! defined if qore_class_set_private_data_value_free() and qore_class_set_private_data_visitor() are available
#define QORE_HAVE_PRIVATE_DATA_VALUE_CHECK 1

//! defined if qore_class_set_private_data_registrable() is available
#define QORE_HAVE_PRIVATE_DATA_REGISTRABLE 1

//! defined if qore_class_set_private_data_immutable() is available
#define QORE_HAVE_PRIVATE_DATA_IMMUTABLE 1

#endif // _QORE_ABSTRACTPRIVATEDATA_H
