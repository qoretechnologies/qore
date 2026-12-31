/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreObject.h

    thread-safe object definition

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

#ifndef _QORE_QOREOBJECT_H

#define _QORE_QOREOBJECT_H

#include <qore/ReferenceHolder.h>

class QoreStringNode;
class QoreHashNode;
class QoreListNode;
class QoreClass;
class QoreMethod;
class QoreValue;
class RuntimeConfig;
class AbstractPrivateData;
class ExceptionSink;

#include <qore/AbstractQoreNode.h>

class AutoVLock;
class VRMutex;
class BuiltinCopy;
class BuiltinNormalMethodVariantBase;
class BuiltinCopyVariantBase;
class QoreExternalMethodVariant;
class QoreProgram;
class QoreTypeInfo;
class ReferenceNode;

//! the implementation of Qore's object data type, reference counted, dynamically-allocated only
/** objects in Qore are unique unless copied explicitly (similar to Java)
    Builtin classes (those classes implemented in C++ as opposed to user classes implemented in the Qore language)
    can have "private data", which is data that maintains the state of the object per that class.  QoreObject
    objects store this data as well as any member data.

    objects have two levels of reference counts - one is for the existence of the c++ object (tRefs below)
    the other is for the scope of the object (the parent QoreReferenceCounter) - when this reaches 0 the
    object will have its destructor run (if it hasn't already been deleted).
    Only when the tRef counter reaches 0, meaning that no more pointers are pointing to this object will the
    object actually be deleted.

    @see QoreClass
*/
class QoreObject : public AbstractQoreNode {
    friend class qore_object_ops;
    friend class qore_object_private;
    friend class ObjectRSetHelper;
    friend class ObjectRSet;
    friend class qore_object_dereference_helper;

public:
    //! creates an object as belonging to the given class, the QoreProgram object is referenced for the life of the object as well
    /**
        @param oc the class of the object being created
        @param p the QoreProgram object where the object "lives", this QoreProgram object is referenced for the life of the object to ensure that it is not deleted while the object still exists (for example, if the object is exported to a parent QoreProgram object)
    */
    DLLEXPORT QoreObject(const QoreClass* oc, QoreProgram* p);

    //! creates an object as belonging to the given class, the QoreProgram object is referenced for the life of the object as well, and the private data is stored with the class ID of the class
    /**
        @param oc the class of the object being created
        @param p the QoreProgram object where the object "lives", this QoreProgram object is referenced for the life of the object to ensure that it is not deleted while the object still exists (for example, if the object is exported to a parent QoreProgram object)
        @param data the private data corresponding to the class ID of the class passed
    */
    DLLEXPORT QoreObject(const QoreClass* oc, QoreProgram* p, AbstractPrivateData* data);

    //! returns true if the object has the given member (note that the member may not have a value)
    DLLEXPORT bool hasMember(const char* mem, ExceptionSink* xsink) const;

    //! returns false unless perl-boolean-evaluation is enabled, in which case it returns false only when empty
    /** @return false unless perl-boolean-evaluation is enabled, in which case it returns false only when empty
    */
    DLLEXPORT virtual bool getAsBoolImpl() const;

    //! concatenate the verbose string representation of the list (including all contained values) to an existing QoreString
    /** used for %n and %N printf formatting
        @param str the string representation of the type will be concatenated to this QoreString reference
        @param foff for multi-line formatting offset, -1 = no line breaks
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @return -1 for exception raised, 0 = OK
    */
    DLLEXPORT virtual int getAsString(QoreString &str, int foff, ExceptionSink* xsink) const;

    //! returns a QoreString giving the verbose string representation of the List (including all contained values)
    /** used for %n and %N printf formatting
        @param del if this is true when the function returns, then the returned QoreString pointer should be deleted, if false, then it must not be
        @param foff for multi-line formatting offset, -1 = no line breaks
        @param xsink if an error occurs, the Qore-language exception information will be added here
        NOTE: Use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using this function directly
        @see QoreNodeAsStringHelper
    */
    DLLEXPORT virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;

    //! performs a the same object with its reference count increased
    DLLEXPORT virtual AbstractQoreNode* realCopy() const;

    //! tests for equality ("deep compare" including all contained values) with possible type conversion (soft compare)
    /**
        @param v the value to compare
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const;

    //! tests for equality ("deep compare" including all contained values) without type conversions (hard compare)
    /**
        @param v the value to compare
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const;

    //! returns the type name as a c string
    DLLEXPORT virtual const char* getTypeName() const;

    //! returns the type name (useful in templates)
    DLLLOCAL static const char* getStaticTypeName() {
        return "object";
    }

    //! returns the type code (useful in templates)
    DLLLOCAL static qore_type_t getStaticTypeCode() {
        return NT_OBJECT;
    }

    //! returns true if this object is a valid instance of the classid passed
    /** @param cid the class ID to check

        @deprecated use validInstanceOf(const QoreClass&) instead
    */
    DLLEXPORT bool validInstanceOf(qore_classid_t cid) const;

    //! returns true if this object is a valid instance of the classid passed
    /** @param qc the class to check
    */
    DLLEXPORT bool validInstanceOf(const QoreClass& qc) const;

    //! returns true if this object is a valid instance of the classid passed; does not check for injected compatibility
    /** @param qc the class to check

        @since %Qore 1.0.3
    */
    DLLEXPORT bool validInstanceOfStrict(const QoreClass& qc) const;

    //! sets the value of the given member to the given value
    /** the value must be already referenced for the assignment to the object
        @param key the name of the member
        @param val the value to set for the member (must be already referenced for the assignment, 0 is OK too)
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @note If a process-wide registration accepted the object (qore_object_is_registered()), the whole graph of the
        new value is marked as registered before it is stored, with no lock of this object held, by a walk that waits
        for the locks of the objects that it reads, calls the private-data visitors of their classes and can release
        the last reference of an object (which runs its destructor); if the graph cannot be marked in full,
        \c SANDBOX-REGISTRATION-ERROR is raised and the member keeps its value (qore#7882).  This function,
        setMemberValue() and the other member-write functions must therefore be called with no lock held that a thread
        holding an object's lock, a private-data visitor or a destructor can wait for (the lock of the caller's own
        private data, if one of its values can be reached from the new value), nor the lock of an object of the new
        value (the walk cannot read that object, and the change is refused).
    */
    DLLEXPORT void setValue(const char* key, QoreValue val, ExceptionSink* xsink);

    //! returns the list of members, caller owns the list returned
    /**
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT QoreListNode* getMemberList(ExceptionSink* xsink) const;

    //! removes a member from the object, if the member's value is an object it is deleted as well (destructor is called)
    /** The member is removed as by the Qore \c delete operator: the key of a member that the class does not declare
        is removed, a declared member keeps its slot with no value, and a member that is not set is not created
        (qore#7179, qore#7208)

        An object that the current code may not delete is not deleted: a system constant object is refused with
        \c SYSTEM-OBJECT-ERROR, and the member is left as it is, unless the member is held in external storage, which
        its accessor clears; for sandboxed code at the enforcement level of tenant isolation, an object that its
        sandbox does not own is refused with \c SANDBOX-OBJECT-ACCESS-ERROR after the member is removed: the object
        is released, not deleted.

        @param key the name of the member to delete
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void deleteMemberValue(const QoreString* key, ExceptionSink* xsink);

    //! removes a member from the object, if the member's value is an object it is deleted as well (destructor is called)
    /** The member is removed as by the Qore \c delete operator: the key of a member that the class does not declare
        is removed, a declared member keeps its slot with no value, and a member that is not set is not created
        (qore#7179, qore#7208)

        An object that the current code may not delete is not deleted: a system constant object is refused with
        \c SYSTEM-OBJECT-ERROR, and the member is left as it is, unless the member is held in external storage, which
        its accessor clears; for sandboxed code at the enforcement level of tenant isolation, an object that its
        sandbox does not own is refused with \c SANDBOX-OBJECT-ACCESS-ERROR after the member is removed: the object
        is released, not deleted.

        @param key the name of the member to delete, assumed to be in the default encoding (QCS_DEFAULT)
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void deleteMemberValue(const char* key, ExceptionSink* xsink);

    //! removes a member from the object without explicitly calling destructors; the value is only dereferenced
    /** objects will be destructed if they go out of scope, however; the member is removed as by the Qore \c remove
        operator: the key of a member that the class does not declare is removed, a declared member keeps its slot
        with no value, and a member that is not set is not created (qore#7179)

        @param key the name of the member to remove
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void removeMember(const QoreString* key, ExceptionSink* xsink);

    //! removes a member from the object without explicitly calling destructors; the value is only dereferenced
    /** objects will be destructed if they go out of scope, however; the member is removed as by the Qore \c remove
        operator: the key of a member that the class does not declare is removed, a declared member keeps its slot
        with no value, and a member that is not set is not created (qore#7179)

        @param key the name of the member to remove, assumed to be in the default encoding (QCS_DEFAULT)
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void removeMember(const char* key, ExceptionSink* xsink);

    //! removes a member from the object without explicitly calling destructors and returns the value removed; the caller owns the reference returned
    /** if a Qore-language exception is raised, the return value is always 0
        @param key the name of the member to remove
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @return the value removed from the object; caller owns the reference
    */
    DLLEXPORT QoreValue takeMember(const QoreString* key, ExceptionSink* xsink);

    //! removes a member from the object without explicitly calling destructors and returns the value removed; the caller owns the reference returned
    /** if a Qore-language exception is raised, the return value is always 0
        @param key the name of the member to remove, assumed to be in the default encoding (QCS_DEFAULT)
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @return the value removed from the object; caller owns the reference
    */
    DLLEXPORT QoreValue takeMember(const char* key, ExceptionSink* xsink);

    //! returns the number of members of the object
    /**
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT int size(ExceptionSink* xsink) const;

    //! tests for equality ("deep compare" including all contained values) with possible type conversion of contained elements (soft compare)
    /**
        @param obj the object to compare
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT bool compareSoft(const QoreObject* obj, ExceptionSink* xsink) const;

    //! tests for equality ("deep compare" including all contained values) with possible type conversion of contained elements (hard compare)
    /**
        @param obj the object to compare
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT bool compareHard(const QoreObject* obj, ExceptionSink* xsink) const;

    //! returns the value of the given member with the reference count incremented, the caller owns any reference returned
    /**
        @param mem the name member to retrieve the value for
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @return the value of the given member with the reference count incremented, the caller owns any reference returned
    */
    DLLEXPORT QoreValue getReferencedMemberNoMethod(const char* mem, ExceptionSink* xsink) const;

    //! Returns a reference to the given member, if the member is valid and accessible
    /**
        @param mem the name member to retrieve the reference for
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @return a reference to the given member; the caller owns any reference returned
    */
    DLLEXPORT ReferenceNode* getReferenceToMember(const char* mem, ExceptionSink* xsink);

    //! returns the value of the given member as an int64
    /**
        @param mem the name member to retrieve the value for
        @param found returns true if the member was found, false if not
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @return the value of the given member as an int64
    */
    DLLEXPORT int64 getMemberAsBigInt(const char* mem, bool& found, ExceptionSink* xsink) const;

    //! retuns all member data of the object (or 0 if there's an exception), caller owns the QoreHashNode reference returned
    /**
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT QoreHashNode* copyData(ExceptionSink* xsink) const;

    //! sets private data for the object against the class ID passed, used in C++ functions implementing Qore constructors
    /** The object takes over the caller's reference to the private data.  A constructor or copy method of a class
        inherited before can have given the object to other code, which can delete it at any time.  If the object is
        deleted before this call, this call lets the private data release what its class has to release without the
        object's destructor (see AbstractDestructorPrivateData), and the private data itself is released with the last
        reference to the object; if the object is deleted after this call, the private data can be released at once.
        So a caller that uses the private data after this call needs a reference of its own, taken before the call;
        what connects the private data to the object is best done before this call.

        @param key the class ID of the class to set the private data for
        @param pd the private data for the given class ID
    */
    DLLEXPORT void setPrivate(qore_classid_t key, AbstractPrivateData* pd);

    //! runs the constructors of the base classes of the object for the builtin constructor that constructs it
    /** Called by a builtin constructor of a class made with QoreClass::setConstructorRunsBaseClassConstructors(),
        which constructs this object in the calling thread, exactly once: runs the constructors of all the base
        classes of the class that have not run yet, as the constructors of the base classes of any class run before
        its constructor, giving \a args to the constructor of the base class \a base (its variant is chosen at run
        time from the arguments, as for a call of the constructor), as the base class argument list of a constructor
        of a %Qore class does (<tt>: Base(args)</tt>); the other base classes are constructed without arguments.

        @param base the base class (direct or indirect) of the class whose constructor is running that gets \a args,
        or \c nullptr if no base class gets arguments
        @param args the arguments of the constructor of \a base (the list is not consumed; can be \c nullptr)
        @param xsink if an exception is raised, it is raised here, and the construction of the object must fail: the
        constructor returns without doing anything more

        @return 0 for success, -1 if an exception was raised

        @throw BASE-CLASS-CONSTRUCTOR-ERROR raised in the following cases:
        - the calling thread is not running a builtin constructor of a class made with
          QoreClass::setConstructorRunsBaseClassConstructors() (ex: it is called outside of such a constructor or in
          another thread)
        - the innermost such constructor that the calling thread is running constructs another object: the
          constructor of such a class that constructs this object cannot make the call while it runs another such
          constructor (ex: the constructor of another object of such a class that it constructs)
        - it has already been called for the construction of this object by the constructor
        - \a base is not a base class of the class whose constructor is running
        - \a args are given (a non-empty list) for a base class without a constructor
        - \a base is a virtual base class of the class (QoreClass::addBuiltinVirtualBaseClass()), which shares the
          private data of the class and takes no arguments
        - \a base has already been constructed or given arguments for the object: a constructor of a %Qore subclass
          gave \a base arguments in its base class argument list (<tt>: Base(args)</tt>), a base class that
          constructed \a base ran first, or the private data of \a base has been set

        Any other class of the object (a %Qore base class of the class or of one of its subclasses, for example) that
        gives \a base arguments in the base class argument list of its constructor after this call raises
        \c BASE-CLASS-CONSTRUCTOR-ERROR when its constructor runs: the arguments of a base class are given once for
        an object.

        Any exception that the constructor of a base class raises is raised here too.

        The variant of the constructor of \a base is chosen at run time: its access is checked as for the
        constructor of the class (as for the base class argument list of a %Qore subclass), and its functional
        domains as for the code that calls this method (normally the code that constructs the object; when a
        callback of another %Program makes the call, that %Program).

        @note if the builtin constructor returns without an exception and without calling this method, or after this
        method failed (if it cleared the exception), a \c BASE-CLASS-CONSTRUCTOR-ERROR exception is raised and the
        construction fails

        @see
        - QoreClass::setConstructorRunsBaseClassConstructors()
        - the feature macro \c _QORE_HAS_BUILTIN_BASE_CLASS_CONSTRUCTOR_ARGS

        @since %Qore 3.0
    */
    DLLEXPORT int execBaseClassConstructors(const QoreClass* base, const QoreListNode* args, ExceptionSink* xsink);

    //! returns the private data corresponding to the class ID passed with an incremented reference count, caller owns the reference
    /**
        @param key the class ID of the class to get the private data for
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT AbstractPrivateData* getReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const;

    //! returns the private data corresponding to the class ID passed with an incremented reference count, caller owns the reference
    /**
        @param key the class ID of the class to get the private data for
        @param xsink if an error occurs, the Qore-language exception information will be added here
        @since %Qore 1.12
    */
    template <class T>
    DLLLOCAL T* getReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const {
        AbstractPrivateData* rv = getReferencedPrivateData(key, xsink);
        assert(!rv || dynamic_cast<T*>(rv));
        return reinterpret_cast<T*>(rv);
    }

    //! returns the private data corresponding to the class ID passed with an incremented reference count if it exists, caller owns the reference
    /**
        @param key the class ID of the class to get the private data for
        @param xsink if an error occurs (the object has already been deleted), the Qore-language exception information will be added here

        @since %Qore 0.8.13
    */
    DLLEXPORT AbstractPrivateData* tryGetReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const;

    //! returns the referenced private data for the class ID if the object is valid and still holds it, otherwise nullptr; never raises
    /** Unlike getReferencedPrivateData() and tryGetReferencedPrivateData(), this never raises an exception: a
        deleted object, an object with no private data, and an object that no longer holds private data for this
        class ID all return nullptr.  It is for hot paths that must poll whether an object still provides a kind of
        private data without paying to build (and discard) an exception when it does not.

        @param key the class ID of the class to get the private data for
        @return the referenced private data (caller owns the reference) or nullptr; never raises

        @since %Qore 3.0
    */
    DLLEXPORT AbstractPrivateData* getReferencedPrivateDataIfExists(qore_classid_t key) const;

    //! Has the garbage collector scan the private data of the class with AbstractScannablePrivateData::scanValues()
    /** Called by private data deriving from AbstractScannablePrivateData when it starts holding a value that needs a
        scan, under its own lock; each call is undone by one call to removePrivateDataScan().

        @param key the class ID of the private data, which must derive from AbstractScannablePrivateData

        @see AbstractScannablePrivateData

        @since %Qore 3.0
    */
    DLLEXPORT void addPrivateDataScan(qore_classid_t key);

    //! Undoes one call to addPrivateDataScan() for the given class ID
    /** Called by the private data when it no longer holds a value that needs a scan, under its own lock.

        @param key the class ID given to addPrivateDataScan()

        @since %Qore 3.0
    */
    DLLEXPORT void removePrivateDataScan(qore_classid_t key);

    //! Marks a value that needs a scan as stored in the object's private data
    /** No scan follows the reference that the private data now holds, so the recursive sets that it changes must not
        trust their reference counts until one has.  Called after the value is stored and while it is still referenced,
        under the private data's lock.

        @param value the value stored; nothing is marked but the object if it does not need a scan

        @see AbstractScannablePrivateData

        @since %Qore 3.0
    */
    DLLEXPORT void privateDataValueStored(const QoreValue& value);

    //! Marks that the object's private data is giving up a value that needs a scan
    /** Called under the private data's lock before the value can be released, or handed out with the private data's
        own reference: the object's recursive set counted that reference as internal.

        @see AbstractScannablePrivateData

        @since %Qore 3.0
    */
    DLLEXPORT void privateDataValuesRemoved();

    //! returns the private data corresponding to the class ID passed with an incremented reference count if it exists, caller owns the reference
    /**
        @param key the class ID of the class to get the private data for
        @param xsink if an error occurs (the object has already been deleted), the Qore-language exception information will be added here

        @since %Qore 1.12
    */
    template <class T>
    DLLLOCAL T* tryGetReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const {
        AbstractPrivateData* rv = tryGetReferencedPrivateData(key, xsink);
        assert(!rv || dynamic_cast<T*>(rv));
        return reinterpret_cast<T*>(rv);
    }

    //! evaluates the given method with the arguments passed and returns the return value, caller owns any reference returned
    /**
        @param name the name of the method to evaluate
        @param args the arguments for the method (may be 0)
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT QoreValue evalMethod(const QoreString* name, const QoreListNode* args, ExceptionSink* xsink);

    //! evaluates the given method with the arguments passed and returns the return value, caller owns any reference returned
    /**
        @param name the name of the method to evaluate, must be in QCS_DEFAULT encoding
        @param args the arguments for the method (may be 0)
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT QoreValue evalMethod(const char* name, const QoreListNode* args, ExceptionSink* xsink);

    //! evaluates the given method with the arguments passed and returns the return value, caller owns the AbstractQoreNode (reference) returned
    /**
        @param method the method to evaluate
        @param args the arguments for the method (may be 0)
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @note a call of a method of a class whose owning Program has been deleted is refused with \c PROGRAM-ERROR if
        any of its variants has a functional domain, as a direct call is; explicit calls to constructors, destructors,
        or copy methods raise \c ILLEGAL-EXPLICIT-METHOD-CALL; pseudo-methods raise \c METHOD-ERROR
    */
    DLLEXPORT QoreValue evalMethod(const QoreMethod& method, const QoreListNode* args, ExceptionSink* xsink);

    //! evaluates the given method with the given class context and arguments passed and returns the return value
    /** The caller owns the AbstractQoreNode (reference) returned

        @param name the method to evaluate
        @param class_ctx the class context for the method evaluation for evaluating private:internal methods
        @param args the arguments for the method (may be 0)
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @return the value returned by the method; the caller owns any reference returned

        @since %Qore 2.0
    */
    DLLEXPORT QoreValue evalMethod(const char* name, const QoreClass* class_ctx, const QoreListNode* args,
            ExceptionSink* xsink);

    //! evaluates the given method with the given class context and arguments passed and returns the return value, caller owns the AbstractQoreNode (reference) returned
    /**
        @param method the method to evaluate
        @param class_ctx the class context for the method evaluation for evaluating private:internal methods
        @param args the arguments for the method (may be 0)
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @return the value returned by the method; the caller owns any reference returned

        @since %Qore 0.9

        @note a call of a method of a class whose owning Program has been deleted is refused with \c PROGRAM-ERROR if
        any of its variants has a functional domain, as a direct call is; explicit calls to constructors, destructors,
        or copy methods raise \c ILLEGAL-EXPLICIT-METHOD-CALL; pseudo-methods raise \c METHOD-ERROR
    */
    DLLEXPORT QoreValue evalMethod(const QoreMethod& method, const QoreClass* class_ctx, const QoreListNode* args, ExceptionSink* xsink);

    //! runs the destructor on the object (if it hasn't already been deleted)
    /**
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void doDelete(ExceptionSink* xsink);

    //! returns a pointer to a QoreClass object if the class ID passed is a valid class in the hierarchy
    /**
        @param cid the class ID passed
        @return a pointer to a QoreClass object if the class ID passed is a valid class in the hierarchy
    */
    DLLEXPORT const QoreClass* getClass(qore_classid_t cid) const;

    //! returns a pointer to the QoreClass object representing the class ID passed if it exists in the class hierarchy and sets a flag indicating if it's privately inherited or not
    /** if the class ID is equal to the current class or is a base class
        of the current class, the appropriate QoreClass pointer will be
        returned.
        @param cid the class ID of the QoreClass to find
        @param priv a flag indicating if the class is privately inherited or not
        @return a pointer to the QoreClass object representing the class ID passed if it exists in the class hierarchy
    */
    DLLEXPORT const QoreClass* getClass(qore_classid_t cid, bool& priv) const;

    //! returns the accessibility of the class in the object's hierachy or Inaccessible the object does not inherit the class at all
    /** @param cls the class to check

        @return the accessibility of the class in the object's hierachy or Inaccessible the object does not inherit the class at all

        @since %Qore 0.9
    */
    DLLEXPORT ClassAccess getClassAccess(const QoreClass& cls) const;

    //! returns a pointer to the QoreClass of this object
    /**
        @return a pointer to the QoreClass of this object
    */
    DLLEXPORT const QoreClass* getClass() const;

    //! returns the concrete parameterized object type, if any
    DLLEXPORT const QoreTypeInfo* getInstantiatedTypeInfo() const;

    //! sets the concrete parameterized object type during construction or copying
    DLLEXPORT void setInstantiatedTypeInfo(const QoreTypeInfo* typeInfo);

    //! returns the name of the class
    /**
        @return the name of the class
    */
    DLLEXPORT const char* getClassName() const;

    //! Returns the unique hash for this object
    /** The hash is computed once at construction with a monotonic ID, so it is
        stable for the object's lifetime and globally unique even when malloc
        reuses addresses.

        @return a referenced QoreStringNode with the unique hash

        @since %Qore 3.0
    */
    DLLEXPORT QoreStringNode* getUniqueHash() const;

    //! returns a pointer to the QoreClass of this object or to the injection target class in case the class was injected
    /**
        @return a pointer to the QoreClass of this object or to the injection target class in case the class was injected

        If the class was not injected, this this method returns the same value as getClass()

        @since %Qore 1.0.3
    */
    DLLEXPORT const QoreClass* getSurfaceClass() const;

    //! returns the name of the class or to the name of the injection target class in case the class was injected
    /**
        @return the name of the class or to the name of the injection target class in case the class was injected

        If the class was not injected, this this method returns the same value as getClassName()

        @since %Qore 1.0.3
    */
    DLLEXPORT const char* getSurfaceClassName() const;

    //! returns true if the object is valid
    /**
        @return true if the object is valid
    */
    DLLEXPORT bool isValid() const;

    //! returns true if the object is valid and not being destroyed
    /** Unlike isValid(), this method returns false while the destructor is running.
        This is useful for detecting objects that are in the process of being deleted
        but whose isValid() would still return true.

        @return true if the object is valid and not in the process of being destroyed

        @since %Qore 3.0
    */
    DLLEXPORT bool isCurrent() const;

    //! returns the QoreProgram object associated with this object
    /** for system objects only (created with the system constructor) this will be 0
        @return the QoreProgram object associated with this object
    */
    DLLEXPORT QoreProgram* getProgram() const;

    //! returns true if the object is a system object (created with the system constructor)
    /**
        @return true if the object is a system object (created with the system constructor)
    */
    DLLEXPORT bool isSystemObject() const;

    //! increments the existence reference count
    /** Will not prolong the scope of the object (use QoreObject::ref() to prolong the scope of the object).
        To derecrement the count, call QoreObject::tDeref()
        @see QoreObject::tDeref()
        @see QoreObject::ref()
    */
    DLLEXPORT void tRef() const;

    //! decrements the existence reference count, when it reaches 0 the C++ object ("this") will be deleted
    /** To increment the existence reference count, call QoreObject::tRef()
        @see QoreObject::tRef()
    */
    DLLEXPORT void tDeref();

    //! increments the standard reference count of the object for references that cannot be part of a recursive graph
    DLLEXPORT void realRef();

    //! decrements the standard reference count of the object for references that cannot be part of a recursive graph
    DLLEXPORT void realDeref(ExceptionSink* xsink);

    //! returns the pointer to the value of the member
    /** if the member exists, the lock is held and added to the AutoVLock "vl", otherwise the lock is released
        an exception will be thrown if the character encoding conversion fails
        also if the object has a deleted status an exception will be thrown
        NOTE: the value returned is not referenced by this function, but rather the object is locked
        @param key the name of the member
        @param vl the AutoVLock container for nested locking
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT QoreValue getMemberValueNoMethod(const QoreString* key, AutoVLock* vl, ExceptionSink* xsink) const;

    //! returns the pointer to the value of the member
    /**
        NOTE: the value returned is not referenced by this function, but rather the object is locked
        @param key the name of the member, assumed to be in the default encoding (QCS_DEFAULT)
        @param vl the AutoVLock container for nested locking
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT QoreValue getMemberValueNoMethod(const char* key, AutoVLock* vl, ExceptionSink* xsink) const;

    //! returns the pointer to the value of the member
    /**
        NOTE: the value returned is not referenced by this function, but rather the object is locked
        @param key the name of the member, assumed to be in the default encoding (QCS_DEFAULT)
        @param cls the class context for private:internal members; may be nullptr
        @param vl the AutoVLock container for nested locking
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @since %Qore 2.0
    */
    DLLEXPORT QoreValue getMemberValueNoMethod(const char* key, const QoreClass* cls, AutoVLock* vl,
            ExceptionSink* xsink) const;

    //! returns the value of the given member as accessed from the given class; caller owns any reference returned
    /** @param key the name of the member, assumed to be in the default encoding (QCS_DEFAULT)
        @param cls the class context for private:internal members; may be nullptr
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @since %Qore 0.9
    */
    DLLEXPORT QoreValue getReferencedMemberNoMethod(const char* key, const QoreClass* cls, ExceptionSink* xsink) const;

    //! sets the value of the given member as accessed from the given class
    /** The reference in \a val is transferred to the object (consuming semantics); callers
        that wish to retain a reference to the value must pass \c val.refSelf() instead.
        This matches the ownership contract of setValue() and avoids leaks when passing
        freshly-allocated heap values.

        @param key the name of the member, assumed to be in the default encoding (QCS_DEFAULT)
        @param cls the class context for private:internal members; may be nullptr
        @param val the value to set; its reference is consumed by this call
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @return 0 = no errors, -1 = Qore-language exception raised

        @since %Qore 0.9
    */
    DLLEXPORT int setMemberValue(const char* key, const QoreClass* cls, QoreValue val, ExceptionSink* xsink);

    //! sets the value of a private:internal member of the given class as it is, without a type check
    /** for the members that the library keeps for a system class, such as the weak reference to the socket of a
        poll operation (qore#6839); the class must declare the member with private:internal access

        @param key the name of the member
        @param cls the class that declares the member
        @param val the value to set; its reference is consumed by this call
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @return 0 = no errors, -1 = Qore-language exception raised

        @since %Qore 3.0
    */
    DLLEXPORT int setInternalMemberValue(const char* key, const QoreClass* cls, QoreValue val, ExceptionSink* xsink);

    //! returns the referenced value of a private:internal member of the given class
    /** for the members that the library keeps for a system class (qore#6839); the read is made in the storage of the
        class directly, without a class context of the thread; the class must declare the member with private:internal
        access

        @param key the name of the member
        @param cls the class that declares the member
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @return the referenced value of the member, or no value if it is not set

        @since %Qore 3.0
    */
    DLLEXPORT QoreValue getReferencedInternalMemberValue(const char* key, const QoreClass* cls,
            ExceptionSink* xsink) const;

    //! call this function when an object's private data is deleted externally
    /** this function will clear the private data and delete the object

        Private data that was set after the deletion of the object is not looked at: it stays until the last reference
        to the object is released.

        @param key the class ID of the class that owns the private data
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT void externalDelete(qore_classid_t key, ExceptionSink* xsink);

    //! executes a normal object method variant
    /** The variant is decided as if the call selected it for the arguments: its functional domains are checked
        against the options of the Program that the method call enters (the Program of the class, if it is not the
        current Program) and, for a builtin method, against those of the calling code, as in a direct call of the
        method; \c INVALID-FUNCTION-ACCESS is raised if they are not allowed

        Explicit calls to constructors, destructors, or copy methods raise \c ILLEGAL-EXPLICIT-METHOD-CALL;
        pseudo-methods or variants not belonging to \a method raise \c METHOD-ERROR

        If \a variant is nullptr, the call selects the variant for the arguments, as the call without a variant does
    */
    DLLEXPORT QoreValue evalMethodVariant(const QoreMethod& method, const QoreExternalMethodVariant* variant,
            const QoreListNode* args, ExceptionSink* xsink);

    //! executes a normal object method variant
    /** The variant is decided as if the call selected it for the arguments: its functional domains are checked
        against the options of the Program that the method call enters (the Program of the class, if it is not the
        current Program) and, for a builtin method, against those of the calling code, as in a direct call of the
        method; \c INVALID-FUNCTION-ACCESS is raised if they are not allowed

        Explicit calls to constructors, destructors, or copy methods raise \c ILLEGAL-EXPLICIT-METHOD-CALL;
        pseudo-methods or variants not belonging to \a method raise \c METHOD-ERROR

        If \a variant is nullptr, the call selects the variant for the arguments, as the call without a variant does

        @since %Qore 0.9
    */
    DLLEXPORT QoreValue evalMethodVariant(const QoreMethod& method, const QoreClass* class_ctx,
                const QoreExternalMethodVariant* variant, const QoreListNode* args, ExceptionSink* xsink);

    //! executes a static method
    /** @since %Qore 0.9

        @note a call of a method of a class whose owning Program has been deleted is refused with \c PROGRAM-ERROR if
        any of its variants has a functional domain, as a direct call is; explicit calls to constructors, destructors,
        or copy methods raise \c ILLEGAL-EXPLICIT-METHOD-CALL; non-static methods and pseudo-methods raise
        \c METHOD-ERROR
    */
    DLLEXPORT static QoreValue evalStaticMethod(const QoreMethod& method, const QoreListNode* args, ExceptionSink* xsink);

    //! executes a static method with the given class context to access private:internal methods
    /** @since %Qore 0.9

        @note a call of a method of a class whose owning Program has been deleted is refused with \c PROGRAM-ERROR if
        any of its variants has a functional domain, as a direct call is; explicit calls to constructors, destructors,
        or copy methods raise \c ILLEGAL-EXPLICIT-METHOD-CALL; non-static methods and pseudo-methods raise
        \c METHOD-ERROR
    */
    DLLEXPORT static QoreValue evalStaticMethod(const QoreMethod& method, const QoreClass* class_ctx,
            const QoreListNode* args, ExceptionSink* xsink);

    //! executes a static method variant
    /** The variant is decided as if the call selected it for the arguments: its functional domains are checked
        against the options of the Program that the method call enters (the Program of the class, if it is not the
        current Program) and, for a builtin method, against those of the calling code, as in a direct call of the
        method; \c INVALID-FUNCTION-ACCESS is raised if they are not allowed

        Explicit calls to constructors, destructors, or copy methods raise \c ILLEGAL-EXPLICIT-METHOD-CALL;
        non-static methods, pseudo-methods, or variants not belonging to \a method raise \c METHOD-ERROR

        If \a variant is nullptr, the call selects the variant for the arguments, as the call without a variant does

        @since %Qore 0.9
    */
    DLLEXPORT static QoreValue evalStaticMethodVariant(const QoreMethod& method,
            const QoreExternalMethodVariant* variant, const QoreListNode* args, ExceptionSink* xsink);

    //! executes a static method variant with the given class context to access private:internal methods
    /** The variant is decided as if the call selected it for the arguments: its functional domains are checked
        against the options of the Program that the method call enters (the Program of the class, if it is not the
        current Program) and, for a builtin method, against those of the calling code, as in a direct call of the
        method; \c INVALID-FUNCTION-ACCESS is raised if they are not allowed

        Explicit calls to constructors, destructors, or copy methods raise \c ILLEGAL-EXPLICIT-METHOD-CALL;
        non-static methods, pseudo-methods, or variants not belonging to \a method raise \c METHOD-ERROR

        If \a variant is nullptr, the call selects the variant for the arguments, as the call without a variant does

        @since %Qore 0.9
    */
    DLLEXPORT static QoreValue evalStaticMethodVariant(const QoreMethod& method, const QoreClass* class_ctx,
            const QoreExternalMethodVariant* variant, const QoreListNode* args, ExceptionSink* xsink);

    //! returns the value of the member with an incremented reference count, or executes the memberGate() method and returns the value
    /**
        @param member the name of the member to get the value for (or evaluate the memberGate() method against)
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @since %Qore 0.9.5 part of the public API
    */
    DLLEXPORT QoreValue evalMember(const QoreString* member, ExceptionSink* xsink);

    //! returns the value of the member with an incremented reference count, or executes the memberGate() method and returns the value
    /**
        @param member the name of the member to get the value for (or evaluate the memberGate() method against); must
        be in the default encoding (normally UTF-8)
        @param xsink if an error occurs, the Qore-language exception information will be added here

        @since %Qore 0.9.5
    */
    DLLEXPORT QoreValue evalMember(const char* member, ExceptionSink* xsink);

    //! Returns the object with the reference count increased
    /** @since %Qore 1.12
    */
    DLLLOCAL QoreObject* objectRefSelf() const {
        ref();
        return const_cast<QoreObject*>(this);
    }

    

    //! retrieves the private data pointer and clears it from the object's private data store, used when executing destructors
    /**
        @param key the class key to use
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLLOCAL AbstractPrivateData* getAndClearPrivateData(qore_classid_t key, ExceptionSink* xsink);

    
    
    
    
    
    
    //! creates the object with the initial data passed as "d", used by the copy constructor
    DLLLOCAL QoreObject(const QoreClass* oc, QoreProgram* p, QoreHashNode* d);

    
    
protected:
    //! runs the destructor if necessary and dereferences all members
    /** Note that other objects could be deleted as well if they
        are members of this object, any exceptions thrown there will also be added to "xsink"
        @param xsink if an error occurs, the Qore-language exception information will be added here
    */
    DLLEXPORT virtual bool derefImpl(ExceptionSink* xsink);

    //! should never be called, does nothing
    /** in debugging builds calls to this function will abort
    */
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

    //! custom reference handler
    DLLLOCAL virtual void customRef() const;

    //! custom dereference handler - with delete
    DLLLOCAL virtual void customDeref(ExceptionSink* xsink);

    //! destructor
    DLLLOCAL virtual ~QoreObject();

private:
    //! the private implementation of the class
    class qore_object_private* priv;

    
    QoreObject(const QoreObject& old) = delete;
    QoreObject& operator=(const QoreObject&) = delete;
};

//! Convenience class for holding temporary / weak references to objects
/** @since %Qore 1.12
*/
class QoreObjectWeakRefHolder {
public:
    DLLLOCAL QoreObjectWeakRefHolder() {
    }

    DLLLOCAL QoreObjectWeakRefHolder(QoreObject* obj) : obj(obj) {
        if (obj) {
            obj->tRef();
        }
    }

    DLLLOCAL ~QoreObjectWeakRefHolder() {
        discard();
    }

    DLLLOCAL QoreObject* release() {
        QoreObject* rv = obj;
        obj = nullptr;
        return rv;
    }

    DLLLOCAL void reset(QoreObject* obj = nullptr) {
        discard();
        this->obj = obj;
    }

    DLLLOCAL QoreObject* operator*() {
        return obj;
    }

    DLLLOCAL const QoreObject* operator*() const {
        return obj;
    }

    DLLLOCAL QoreObject* operator->() {
        return obj;
    }

    DLLLOCAL const QoreObject* operator->() const {
        return obj;
    }

    DLLLOCAL operator bool() {
        return (bool)obj;
    }

    DLLLOCAL operator bool() const {
        return (bool)obj;
    }

private:
    QoreObject* obj = nullptr;

    DLLLOCAL void discard() {
        if (obj) {
            obj->tDeref();
        }
    }

    void* operator new(size_t) = delete;
    QoreObjectWeakRefHolder(const QoreObjectWeakRefHolder& old) = delete;
    QoreObjectWeakRefHolder& operator=(QoreObjectWeakRefHolder& orig) = delete;
};

//! convenience class for holding AbstractPrivateData references
template <class T>
class PrivateDataRefHolder : public ReferenceHolder<T> {
public:
    DLLLOCAL PrivateDataRefHolder(ExceptionSink* xsink) : ReferenceHolder<T>(xsink) {
    }

    DLLLOCAL PrivateDataRefHolder(const QoreObject* o, qore_classid_t cid, ExceptionSink* xsink) : ReferenceHolder<T>(reinterpret_cast<T*>(o->getReferencedPrivateData(cid, xsink)), xsink) {
    }

    //! assigns a new pointer to the holder, dereferences the current pointer if any
    DLLLOCAL void operator=(T *nv) {
        if (this->p)
            this->p->deref(this->xsink);
        this->p = nv;
    }
};

//! convenience class for holding AbstractPrivateData references
template <class T>
class TryPrivateDataRefHolder : public ReferenceHolder<T> {
public:
    DLLLOCAL TryPrivateDataRefHolder(const QoreObject* o, qore_classid_t cid, ExceptionSink* xsink) : ReferenceHolder<T>(reinterpret_cast<T*>(o->tryGetReferencedPrivateData(cid, xsink)), xsink) {
    }

    //! assigns a new pointer to the holder, dereferences the current pointer if any
    DLLLOCAL void operator=(T *nv) {
        if (this->p)
            this->p->deref(this->xsink);
        this->p = nv;
    }
};

class QorePrivateObjectAccessHelper {
public:
    DLLLOCAL QorePrivateObjectAccessHelper(ExceptionSink* xs) : xsink(xs), ptr(0) {
    }

    DLLLOCAL operator bool() const {
        return (bool)ptr;
    }

private:
    DLLLOCAL QorePrivateObjectAccessHelper(const QorePrivateObjectAccessHelper&) = delete;
    DLLLOCAL QorePrivateObjectAccessHelper& operator=(const QorePrivateObjectAccessHelper&) = delete;
    DLLLOCAL void* operator new(size_t) = delete;

protected:
    ExceptionSink* xsink;
    void* ptr;
};

//! RAII helper that holds a strong ("real") reference to a QoreObject
/** Calls realRef() in the constructor and realDeref() in the destructor.
    Used to keep an object alive during a method call on it.

    @since %Qore 3.0
*/
class QoreObjectRealRefHelper {
public:
    DLLLOCAL QoreObjectRealRefHelper(QoreObject* obj, ExceptionSink* xsink) : obj(obj), xsink(xsink) {
        obj->realRef();
    }

    DLLLOCAL ~QoreObjectRealRefHelper() {
        obj->realDeref(xsink);
    }

private:
    DLLLOCAL QoreObjectRealRefHelper(const QoreObjectRealRefHelper&) = delete;
    DLLLOCAL QoreObjectRealRefHelper& operator=(const QoreObjectRealRefHelper&) = delete;
    DLLLOCAL void* operator new(size_t) = delete;

    QoreObject* obj;
    ExceptionSink* xsink;
};

#endif
