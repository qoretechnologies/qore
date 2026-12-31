/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreClass.h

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

#ifndef _QORE_QORECLASS_H

#define _QORE_QORECLASS_H

class BinaryNode;
class DateTimeNode;
class QoreNumberNode;

class QoreProgram;
class QoreNamespace;
class QoreHashNode;
class QoreListNode;
class QoreString;
class QoreStringNode;
class QoreValue;
class QoreTypeInfo;
class ExceptionSink;
class RuntimeConfig;
class QoreObject;
class AbstractPrivateData;
class TypedHashDecl;
class QoreExternalProgramLocation;
class QoreExternalMemberBase;
class QoreExternalConstant;

#include <qore/common.h>
#include <qore/Restrictions.h>
#include <qore/QoreLib.h>

#include <cstdarg>
#include <memory>
#include <string>
#include <vector>

// all qore class IDs
DLLEXPORT extern qore_classid_t CID_AUTOGATE;
DLLEXPORT extern qore_classid_t CID_AUTOLOCK;
DLLEXPORT extern qore_classid_t CID_AUTOREADLOCK;
DLLEXPORT extern qore_classid_t CID_AUTOWRITELOCK;
DLLEXPORT extern qore_classid_t CID_CONDITION;
DLLEXPORT extern qore_classid_t CID_COUNTER;
DLLEXPORT extern qore_classid_t CID_DATASOURCE;
DLLEXPORT extern qore_classid_t CID_DATASOURCEPOOL;
DLLEXPORT extern qore_classid_t CID_FILE;
DLLEXPORT extern qore_classid_t CID_FTPCLIENT;
DLLEXPORT extern qore_classid_t CID_FUTURE;
DLLEXPORT extern qore_classid_t CID_GATE;
DLLEXPORT extern qore_classid_t CID_GETOPT;
DLLEXPORT extern qore_classid_t CID_HTTPCLIENT;
DLLEXPORT extern qore_classid_t CID_MUTEX;
DLLEXPORT extern qore_classid_t CID_PROGRAM;
DLLEXPORT extern qore_classid_t CID_PROGRAMDEBUG;
DLLEXPORT extern qore_classid_t CID_PROMISE;
DLLEXPORT extern qore_classid_t CID_QUEUE;
DLLEXPORT extern qore_classid_t CID_RWLOCK;
DLLEXPORT extern qore_classid_t CID_SSLCERTIFICATE;
DLLEXPORT extern qore_classid_t CID_SSLPRIVATEKEY;
DLLEXPORT extern qore_classid_t CID_SEQUENCE;
DLLEXPORT extern qore_classid_t CID_SOCKET;
DLLEXPORT extern qore_classid_t CID_TERMIOS;
DLLEXPORT extern qore_classid_t CID_INPUTSTREAM;
DLLEXPORT extern qore_classid_t CID_OUTPUTSTREAM;
DLLEXPORT extern qore_classid_t CID_INPUTSTREAMBASE;
DLLEXPORT extern qore_classid_t CID_OUTPUTSTREAMBASE;
DLLEXPORT extern qore_classid_t CID_PROGRAM;
DLLEXPORT extern qore_classid_t CID_SERIALIZABLE;
DLLEXPORT extern qore_classid_t CID_ABSTRACTPOLLABLEIOOBJECT;
DLLEXPORT extern qore_classid_t CID_ABSTRACTPOLLABLEIOOBJECTBASE;
DLLEXPORT extern qore_classid_t CID_ABSTRACTPOLLOPERATION;
DLLEXPORT extern qore_classid_t CID_SOCKETPOLLOPERATIONBASE;
DLLEXPORT extern qore_classid_t CID_SOCKETPOLLOPERATION;
DLLEXPORT extern qore_classid_t CID_FILEPOLLOPERATIONBASE;
DLLEXPORT extern qore_classid_t CID_FILEPOLLOPERATION;
DLLEXPORT extern qore_classid_t CID_HTTP3CLIENTPOLLOPERATIONBASE;
DLLEXPORT extern qore_classid_t CID_HTTP3SERVERPOLLOPERATION;
DLLEXPORT extern qore_classid_t CID_POLLPIPELINE;
DLLEXPORT extern qore_classid_t CID_ABSTRACTHTTPPOLLCONNECTION;
DLLEXPORT extern qore_classid_t CID_EVENTLOOP;
DLLEXPORT extern qore_classid_t CID_EVENTNOTIFIER;
DLLEXPORT extern qore_classid_t CID_LOGGERINTERFACEBASE;
DLLEXPORT extern qore_classid_t CID_SANDBOXMANAGER;

DLLEXPORT extern QoreClass* QC_ABSTRACTPOLLABLEIOOBJECT;
DLLEXPORT extern QoreClass* QC_ABSTRACTPOLLABLEIOOBJECTBASE;
DLLEXPORT extern QoreClass* QC_ABSTRACTPOLLOPERATION;
DLLEXPORT extern QoreClass* QC_CONDITION;
DLLEXPORT extern QoreClass* QC_COUNTER;
DLLEXPORT extern QoreClass* QC_FILEPOLLOPERATIONBASE;
DLLEXPORT extern QoreClass* QC_FILEPOLLOPERATION;
DLLEXPORT extern QoreClass* QC_FUTURE;
DLLEXPORT extern QoreClass* QC_EVENTLOOP;
DLLEXPORT extern QoreClass* QC_HTTP3CLIENTPOLLOPERATIONBASE;
DLLEXPORT extern QoreClass* QC_HTTPCLIENT;
DLLEXPORT extern QoreClass* QC_LOGGERINTERFACEBASE;
DLLEXPORT extern QoreClass* QC_MUTEX;
DLLEXPORT extern QoreClass* QC_PROMISE;
DLLEXPORT extern QoreClass* QC_QUEUE;
DLLEXPORT extern QoreClass* QC_PROGRAM;
DLLEXPORT extern QoreClass* QC_RWLOCK;
DLLEXPORT extern QoreClass* QC_SERIALIZABLE;
DLLEXPORT extern QoreClass* QC_SOCKETPOLLOPERATIONBASE;
DLLEXPORT extern QoreClass* QC_SOCKETPOLLOPERATION;
DLLEXPORT extern QoreClass* QC_SSLCERTIFICATE;
DLLEXPORT extern QoreClass* QC_SSLPRIVATEKEY;
DLLEXPORT extern QoreClass* QC_SANDBOXMANAGER;

class BCList;
class BCSMList;
class BCAList;
class QoreObject;
class QoreClass;
class BCEAList;
class ParamList;
class QoreMemberInfo;
class BuiltinMethod;
class AbstractQoreFunctionVariant;
class AbstractFunctionSignature;
class UserMethod;
class BCANode;
class qore_method_private;
class MethodFunctionBase;
class NamedScope;
class ConstantList;
class MethodVariantBase;

class QoreExternalVariant;
class QoreExternalMethodVariant;
class QoreExternalNormalMember;
class QoreExternalStaticMember;
class QoreExternalProgramLocation;
class QoreExternalMethodFunction;
class QoreExternalMemberVarBase;
class QoreExternalStaticMember;
class QoreExternalNormalMember;
class QoreExternalConstant;

//! The operation requested from a builtin class's external member write gate
/** @since %Qore 3.0 */
enum class QoreMemberWriteOp {
    Assign, //!< Store the supplied value in external storage
    Remove, //!< Remove the external member and return its previous value
    Delete, //!< Remove the external member and return its previous value for deletion by Qore
};

//! A callback that owns writes to undeclared object members
/** The object, private data, member name and assigned value are borrowed for the duration of the call.
    The private data belongs to the class that registered the callback and remains referenced during the call.
    No Qore object or lvalue lock is held. The callback must implement any external synchronization and sandbox
    checks its operation needs. Return NOTHING for Assign, or an owned previous value for Remove/Delete.
    Raise errors through xsink; a returned value is released on error. The value argument is NOTHING for
    Remove/Delete. Returning NOTHING for a missing member is allowed.
    @since %Qore 3.0
*/
using q_member_write_gate_t = QoreValue (*)(QoreObject* self, AbstractPrivateData* data, const char* member,
    QoreValue value, QoreMemberWriteOp operation, ExceptionSink* xsink);

//! A callback that tells whether an external builtin variant with QCF_CONDITIONAL_ACCESS can be called now
/** @param qc the class that the variant's method belongs to (the class that registered the callback)
    @param ptr the module data registered with the variant (the \c ptr argument of QoreClass::addMethod(),
    addConstMethod(), addStaticMethod() or addConstructor())

    @return true if the variant can be called now; false if the run-time variant search is to take another variant

    @note called by the run-time variant search for every variant with QCF_CONDITIONAL_ACCESS that it considers, from
    any thread and concurrently, without any %Qore lock held: it must be thread safe and cheap (such as a read of a
    cached flag), must not call %Qore code, and must not raise an exception.  If an exception escapes a function without
    an exception specification, %Qore catches it and takes the variant as one that cannot be called now (a debug build
    of %Qore reports the first such exception of the process, of any class, on stderr, with the method's name and the
    exception's message); a function declared \c noexcept that throws terminates the process (std::terminate()) before
    %Qore can catch anything.  The type has no exception specification, so that the header is the same from C++11 on (an
    exception specification is not part of a type alias before C++17) and the setter has the same symbol for modules
    built with any standard

    @see QoreClass::setVariantCallableCheck()

    @since %Qore 3.0
*/
using q_external_variant_callable_t = bool (*)(const QoreClass& qc, const void* ptr);

//! A callback that tells whether an external builtin variant with QCF_CONDITIONAL_ACCESS can be called for an object
/** @param qc the class that the variant's method belongs to (the class that registered the callback)
    @param ptr the module data registered with the variant (the \c ptr argument of QoreClass::addMethod(),
    addConstMethod(), addStaticMethod() or addConstructor())
    @param self the object that the call is made for: the object of a normal method call, the new object of a
    constructor call (also of a subclass, as for a call of a base class constructor); nullptr for a static method call

    @return true if the variant can be called now for \a self; false if the run-time variant search is to take another
    variant

    @note the same rules as for @ref q_external_variant_callable_t apply: called from any thread and concurrently,
    without any %Qore lock held, it must be thread safe and cheap, must not call %Qore code, and must not raise an
    exception.  It may read \a self (for example its Program with QoreObject::getProgram()), which is valid for the
    call, but must not keep it

    @see QoreClass::setVariantCallableObjectCheck()

    @since %Qore 3.0
*/
using q_external_variant_callable_object_t = bool (*)(const QoreClass& qc, const void* ptr, const QoreObject* self);

//! A callback that reads a declared member whose value is held in external storage
/** @param self the object; borrowed for the duration of the call
    @param data the object's private data for the class that declared the member; referenced for the duration of
    the call
    @param member the name of the member
    @param ptr the module data registered with the member
    @param xsink Qore-language exception information should be stored here by calling ExceptionSink::raiseException()

    @return a new reference to the member's current value; the member's declared type is applied to it as it is to
    an assigned value, so a value that the type rejects raises an exception in the reading code

    @note called without any %Qore object or lvalue lock held; the module makes its own storage safe for concurrent
    access, and the callback can call %Qore code

    @see QoreClass::addBuiltinMemberWithAccessors()

    @since %Qore 3.0
*/
using q_member_get_t = QoreValue (*)(QoreObject* self, AbstractPrivateData* data, const char* member,
    const void* ptr, ExceptionSink* xsink);

//! A callback that writes a declared member whose value is held in external storage
/** @param self the object; borrowed for the duration of the call
    @param data the object's private data for the class that declared the member; referenced for the duration of
    the call
    @param member the name of the member
    @param ptr the module data registered with the member
    @param value the value assigned, already accepted by the member's declared type; borrowed for the duration of the
    call, so a module that stores it must take its own reference; \c NOTHING when the member is removed or deleted
    @param xsink Qore-language exception information should be stored here by calling ExceptionSink::raiseException()

    @note called without any %Qore object or lvalue lock held, once the assignment is complete; the module makes its
    own storage safe for concurrent access, and the callback can call %Qore code

    @see QoreClass::addBuiltinMemberWithAccessors()

    @since %Qore 3.0
*/
using q_member_set_t = void (*)(QoreObject* self, AbstractPrivateData* data, const char* member, const void* ptr,
    QoreValue value, ExceptionSink* xsink);

//! A callback that releases the module data registered with a declared member held in external storage
/** Called once, when the last class that declares or inherits the member is destroyed

    @param ptr the module data registered with the member

    @see QoreClass::addBuiltinMemberWithAccessors()

    @since %Qore 3.0
*/
using q_member_del_t = void (*)(const void* ptr);

//! method type enum
/** @since %Qore 0.9
*/
enum method_type_e {
    MT_None = 0, // not a method function/variant
    MT_Normal = 1,
    MT_Static = 2,
    MT_Constructor = 3,
    MT_Destructor = 4,
    MT_Copy = 5,
    MT_Pseudo = 6,
};

//! a method in a QoreClass
/** methods can be implemented in the Qore language (user methods) or in C++ (builtin methods)
    @see QoreClass
 */
class QoreMethod {
    friend class qore_method_ops;
    friend class StaticMethodCallNode;
    friend class QoreObject;
    friend class qore_class_private;
    friend class qore_method_private;
    friend class BCList;

private:
    //! private implementation of the method
    class qore_method_private* priv;

    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL QoreMethod(const QoreMethod&);

    //! this function is not implemented; it is here as a private function in order to prohibit it from being used
    DLLLOCAL QoreMethod& operator=(const QoreMethod&);

public:
    //! returns true if all variants of the method are user variants
    /** @return true if all variants of the method are user variants
    */
    DLLEXPORT bool isUser() const;

    //! returns true if all variants of the method are builtin variants
    /** @return true if all variants of the method are builtin variants
    */
    DLLEXPORT bool isBuiltin() const;

    //! returns true if all overloaded variants of a methods are private or class internal, false if at least one variant is public
    /** @return true if all overloaded variants of a methods are private or class internal, false if at least one variant is public
    */
    DLLEXPORT bool isPrivate() const;

    //! returns the lowest access code of all variants in the method
    DLLEXPORT ClassAccess getAccess() const;

    //! returns true if the method is static
    /**
         @return true if the method is static
    */
    DLLEXPORT bool isStatic() const;

    //! returns the method's name
    /**
         @return the method's name
    */
    DLLEXPORT const char* getName() const;

    //! returns the method's name
    /**
         @return the method's name
    */
    DLLEXPORT const std::string& getNameStr() const;

    //! returns a pointer to the parent class
    DLLEXPORT const QoreClass* getClass() const;

    //! returns the class name for the method
    DLLEXPORT const char* getClassName() const;

    //! returns true if a variant with the given parameter signature already exists in the method
    DLLEXPORT bool existsVariant(const type_vec_t& paramTypeInfo) const;

    /* returns the return type information for the method if it is available and if
        there is only one return type (there can be more return types if the method is
        overloaded)
    */
    DLLEXPORT const QoreTypeInfo* getUniqueReturnTypeInfo() const;

    //! evaluates the method and returns the value, does not reference the object for the call
    /** @note this method should only be used when the caller can guarantee that the object will not go out of scope during the call;
        explicit calls to constructors, destructors, or copy methods raise \c ILLEGAL-EXPLICIT-METHOD-CALL;
        pseudo-methods raise \c METHOD-ERROR

        @since %Qore 0.8.12
    */
    DLLEXPORT QoreValue execManaged(QoreObject* self, const QoreListNode* args, ExceptionSink* xsink) const;

    //! returns the type of method
    /** @since %Qore 0.9
    */
    DLLEXPORT method_type_e getMethodType() const;

    //! returns the function for the method
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreExternalMethodFunction* getFunction() const;

    DLLLOCAL QoreMethod(const QoreClass* p_class, MethodFunctionBase* n_func, bool n_static = false);

    // non-exported destructor
    DLLLOCAL ~QoreMethod();
};

//! an abstract class for class-specific external user data
/** @since %Qore 0.8.13
 */
class AbstractQoreClassUserData {
public:
    DLLEXPORT virtual ~AbstractQoreClassUserData();

    //! for reference-counted classes, returns the same object with the reference count incremented
    virtual AbstractQoreClassUserData* copy() const = 0;

    //! for non-reference counted classes, deletes the object immediately
    virtual void doDeref() = 0;
};

//! A holder class for AbstractQoreClassUserData objects
/** @since %Qore 2.0
*/
class QoreClassUserDataHolder {
public:
    //! Creates the object
    DLLLOCAL QoreClassUserDataHolder(AbstractQoreClassUserData* d) : d(d) {
    }

    //! Destroys the object by calling doDeref() on the user data object if it's still managed
    DLLLOCAL ~QoreClassUserDataHolder() {
        if (d) {
            d->doDeref();
        }
    }

    //! Returns the user data object if still managed
    DLLLOCAL AbstractQoreClassUserData* release() {
        AbstractQoreClassUserData* rv = d;
        d = nullptr;
        return rv;
    }

    //! Returns true if the user data object is still managed
    DLLLOCAL operator bool() const {
        return d ? true : false;
    }

    //! Returns the user data object, if any
    DLLLOCAL const AbstractQoreClassUserData* operator*() const {
        return d;
    }

    //! Returns the user data object, if any
    DLLLOCAL AbstractQoreClassUserData* operator*() {
        return d;
    }

    //! Returns the user data object, if any
    DLLLOCAL const AbstractQoreClassUserData* operator->() const {
        return d;
    }

    //! Returns the user data object, if any
    DLLLOCAL AbstractQoreClassUserData* operator->() {
        return d;
    }

private:
    //! The user data object being managed
    AbstractQoreClassUserData* d;
};

//! defines a Qore-language class
/** Qore's classes can be either implemented by Qore language code (user classes)
    or in C++ (builtin classes), or both, as in the case of a builtin class that
    also has user methods.
*/
class QoreClass {
    friend class BCList;
    friend class BCNode;
    friend class BCSMList;
    friend class qore_object_private;
    friend class qore_class_private;
    friend class QoreObject;
    friend class BCANode;
    friend class qore_method_private;
    friend class QoreMethodIterator;
    friend class QoreStaticMethodIterator;
    friend class ConstructorMethodFunction;
    friend class QoreBuiltinClass;
    friend class QoreParseClass;

public:
    //! creates the QoreClass object and assigns the name and the functional domain
    /** @note class names and subnamespaces names must be unique in a namespace; i.e. no class may have the same name as a subnamespace within a namespace and vice-versa
        @param n_name the name of the class
        @param ns_path the full pathname of the class with namespaces, including the root "::" namespace as the
        leading element
        @param n_domain the functional domain of the class to be used to enforce functional restrictions within a Program object

        @see QoreProgram

        @since %Qore 1.0
    */
    DLLEXPORT QoreClass(std::string&& n_name, std::string&& ns_path, int64 n_domain = QDOM_DEFAULT);

    //! creates the QoreClass object and assigns the name and the functional domain
    /** @note class names and subnamespaces names must be unique in a namespace; i.e. no class may have the same name as a subnamespace within a namespace and vice-versa
        @param n_name the name of the class
        @param ns_path the full pathname of the class with namespaces, including the root "::" namespace as the
        leading element
        @param n_domain the functional domain of the class to be used to enforce functional restrictions within a Program object

        @see QoreProgram

        @since %Qore 1.0
    */
    DLLEXPORT QoreClass(const char* n_name, const char* ns_path, int64 n_domain = QDOM_DEFAULT);

    //! creates the QoreClass object and assigns the name, the functional domain, and a custom QoreTypeInfo object created with AbstractQoreClassTypeInfoHelper
    /** @note class names and subnamespaces names must be unique in a namespace; i.e. no class may have the same name
        as a subnamespace within a namespace and vice-versa

        @param n_name the name of the class
        @param ns_path the full pathname of the class with namespaces, including the root "::" namespace as the
        leading element
        @param n_domain the functional domain of the class to be used to enforce functional restrictions within a
        Program object
        @param n_typeInfo the custom QoreTypeInfo object created with AbstractQoreClassTypeInfoHelper

        @see QoreProgram
        @see AbstractQoreClassTypeInfoHelper

        @since %Qore 1.0
    */
    DLLEXPORT QoreClass(const char* n_name, const char* ns_path, int64 n_domain, const QoreTypeInfo* n_typeInfo);

    //! copy constructor
    /** should be only called under the appropriate lock (ex: program parse lock while parsing)
    */
    DLLEXPORT QoreClass(const QoreClass& old);

    //! Called when a class is copied for import
    /** @since %Qore 0.9.5
    */
    DLLEXPORT virtual QoreClass* copyImport();

    //! Called when a class is copied
    /** @since %Qore 0.9.5
    */
    DLLEXPORT virtual QoreClass* copy();

    //! Returns the owning QoreProgram object (if not the static system namespace)
    /** @return the owning %Program, or @c nullptr if the class has no owning namespace; that is the
        case for a class not assigned to a namespace and for one that outlived the namespace which
        declared it (the declaring %Program's namespace tree is destroyed while the class itself can
        still be referenced)

        @since Qore 0.9.5
    */
    DLLEXPORT QoreProgram* getProgram() const;

    //! Returns the source QoreProgram object — the program where the class was originally declared.
    /** Distinct from @ref getProgram() which returns the program currently hosting the class
        (for an imported class, the importer).  This accessor returns the original source
        program preserved across imports via @c qore_class_private::spgm.

        Imported classes hold a strong reference (regular @c ref(), not @c depRef) on the
        source program for as long as the import exists, so the source is guaranteed alive
        while the returned pointer is in scope.

        Returns @c nullptr for builtin/system classes that have no associated program.

        @since %Qore 3.0.0
    */
    DLLEXPORT QoreProgram* getSourceProgram() const;

    //! adds a builtin method variant to a class
    /** @par Example:
        @code
        // the actual function can be declared with the class to be expected as the private data as follows:
        static QoreValue AL_lock(QoreObject* self, QoreAutoLock* m, const QoreListNode* args, RuntimeConfig& rc,
            ExceptionSink* xsink);
        ...
        // and then casted to (q_method_t) in the addMethod call:
        QC_AutoLock->addMethod("lock", (q_method_t)AL_lock, Public, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
        @endcode

        in debuggging mode, the call will abort if the name of the method is
        "constructor", "destructor", or "copy", or if the method already exists
        in the class.
        To set the constructor method, call QoreClass::setConstructor().
        To set the destructor method, call QoreClass::setDestructor().
        To set the copy method, call QoreClass::setCopy().

        @param n_name the name of the method, must be unique in the class
        @param meth the method to be added
        @param access the access modifier for the method variant
        @param n_flags code flags
        @param n_domain functional domain
        @param returnTypeInfo the return type of the method
        @param num_params the number of parameters

        @see Qoreclass::addStaticMethod()
        @see QoreClass::setConstructor()
        @see QoreClass::setDestructor()
        @see QoreClass::setCopy()
    */
    DLLEXPORT void addMethod(const char* n_name, q_method_t meth, ClassAccess access = Public, int64 n_flags = QCF_NO_FLAGS, int64 n_domain = QDOM_DEFAULT, const QoreTypeInfo* returnTypeInfo = 0, unsigned num_params = 0, ...);

    //! adds a const builtin method variant to a class with extended information
    /** Const method metadata is separate from code flags such as QCF_CONSTANT and
        controls whether a method may be called through a statically readonly
        receiver.

        @param n_name the name of the method, must be unique in the class
        @param meth the method to be added
        @param access the access modifier for the method variant
        @param n_flags code flags
        @param n_domain functional domain
        @param returnTypeInfo the return type of the method
        @param num_params the number of parameters

        @since %Qore 3.0
    */
    DLLEXPORT void addConstMethod(const char* n_name, q_method_t meth, ClassAccess access = Public,
        int64 n_flags = QCF_NO_FLAGS, int64 n_domain = QDOM_DEFAULT, const QoreTypeInfo* returnTypeInfo = 0,
        unsigned num_params = 0, ...);

    //! adds a builtin method variant to a class with the calling convention for external modules
    /** @par Example:
        @code
        // the actual function can be declared with the class to be expected as the private data as follows:
        static QoreValue AL_lock(const QoreMethod& method, const void* ptr, QoreObject* self, QoreAutoLock* m,
            const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink)
        ...
        // and then casted to (q_method_t) in the addMethod call:
        QC_AutoLock->addMethod(nullptr, "lock", (q_external_method_t)AL_lock, Public, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
        @endcode

        in debuggging mode, the call will abort if the name of the method is
        "constructor", "destructor", or "copy", or if the method already exists
        in the class.
        To set the constructor method, call QoreClass::addConstructor().
        To set the destructor method, call QoreClass::setDestructor().
        To set the copy method, call QoreClass::setCopy().

        @param ptr user-defined data that will be included in the call to \a meth
        @param n_name the name of the method, must be unique in the class
        @param meth the method to be added
        @param access the access modifier for the method variant
        @param n_flags code flags
        @param n_domain functional domain
        @param returnTypeInfo the return type of the method
        @param n_typeList a list of type information for parameters to the variant
        @param defaultArgList a list of default arguments to each parameter
        @param n_names a list of parameter names

        @see Qoreclass::addStaticMethod()
        @see QoreClass::addConstructor()
        @see QoreClass::setDestructor()
        @see QoreClass::setCopy()

        @since %Qore 0.8.13
    */
    DLLEXPORT void addMethod(const void* ptr, const char* n_name, q_external_method_t meth, ClassAccess access = Public, int64 n_flags = QCF_NO_FLAGS, int64 n_domain = QDOM_DEFAULT, const QoreTypeInfo* returnTypeInfo = 0, const type_vec_t& n_typeList = type_vec_t(), const arg_vec_t& defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t());

    //! adds a const builtin method variant to a class with the calling convention for external modules
    /** Const method metadata is separate from code flags such as QCF_CONSTANT and
        controls whether a method may be called through a statically readonly
        receiver.

        @param ptr user-defined data that will be included in the call to \a meth
        @param n_name the name of the method, must be unique in the class
        @param meth the method to be added
        @param access the access modifier for the method variant
        @param n_flags code flags
        @param n_domain functional domain
        @param returnTypeInfo the return type of the method
        @param n_typeList a list of type information for parameters to the variant
        @param defaultArgList a list of default arguments to each parameter
        @param n_names a list of parameter names

        @since %Qore 3.0
    */
    DLLEXPORT void addConstMethod(const void* ptr, const char* n_name, q_external_method_t meth,
        ClassAccess access = Public, int64 n_flags = QCF_NO_FLAGS, int64 n_domain = QDOM_DEFAULT,
        const QoreTypeInfo* returnTypeInfo = 0, const type_vec_t& n_typeList = type_vec_t(),
        const arg_vec_t& defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t());

    //! adds a builtin static method with extended information; additional functional domain info, return and parameter type info
    DLLEXPORT void addStaticMethod(const char* n_name, q_func_t meth, ClassAccess access = Public, int64 n_flags = QCF_NO_FLAGS, int64 n_domain = QDOM_DEFAULT, const QoreTypeInfo* returnTypeInfo = 0, unsigned num_params = 0, ...);

    //! adds a builtin static method with extended information; additional functional domain info, return and parameter type info
    /** @since %Qore 0.9
    */
    DLLEXPORT void addStaticMethod(const void* ptr, const char* n_name, q_external_static_method_t meth, ClassAccess access = Public, int64 n_flags = QCF_NO_FLAGS, int64 n_domain = QDOM_DEFAULT, const QoreTypeInfo* returnTypeInfo = 0, const type_vec_t& n_typeList = type_vec_t(), const arg_vec_t& defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t());

    //! adds an unimplemented abstract method variant to the class with extended information; with return and parameter type info
    DLLEXPORT void addAbstractMethod(const char* n_name, ClassAccess access = Public, int64 n_flags = QCF_NO_FLAGS, const QoreTypeInfo* returnTypeInfo = 0, unsigned num_params = 0, ...);

    //! adds an unimplemented const abstract method variant to the class with return and parameter type info
    /** Const method metadata is separate from code flags such as QCF_CONSTANT and
        controls whether a derived implementation may satisfy the abstract
        method for readonly receivers.

        @param n_name the name of the method, must be unique in the class
        @param access the access modifier for the method variant
        @param n_flags code flags
        @param returnTypeInfo the return type of the method
        @param num_params the number of parameters

        @since %Qore 3.0
    */
    DLLEXPORT void addConstAbstractMethod(const char* n_name, ClassAccess access = Public,
        int64 n_flags = QCF_NO_FLAGS, const QoreTypeInfo* returnTypeInfo = 0, unsigned num_params = 0, ...);

    //! adds an unimplemented abstract method variant to the class with return and parameter type info
    DLLEXPORT void addAbstractMethod(const char* n_name, ClassAccess access, int64 n_flags, const QoreTypeInfo* returnTypeInfo, const type_vec_t& n_typeList, const arg_vec_t& defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t());

    //! adds an unimplemented const abstract method variant to the class with return and parameter type info
    /** @param n_name the name of the method, must be unique in the class
        @param access the access modifier for the method variant
        @param n_flags code flags
        @param returnTypeInfo the return type of the method
        @param n_typeList a list of type information for parameters to the variant
        @param defaultArgList a list of default arguments to each parameter
        @param n_names a list of parameter names

        @since %Qore 3.0
    */
    DLLEXPORT void addConstAbstractMethod(const char* n_name, ClassAccess access, int64 n_flags,
        const QoreTypeInfo* returnTypeInfo, const type_vec_t& n_typeList,
        const arg_vec_t& defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t());

    //! sets the builtin destructor method for the class
    /** you only need to implement destructor methods if the destructor should destroy the object
        before the reference count reaches zero.
        @param m the destructor method to run
        @code
        // the actual function can be declared with the class to be expected as the private data as follows:
        static void AL_destructor(QoreObject* self, QoreAutoLock* al, RuntimeConfig& rc, ExceptionSink* xsink);
        ...
        // and then casted to (q_destructor_t) in the setDestructor call:
        QC_AutoLock->setDestructor((q_destructor_t)AL_destructor);
        @endcode
    */
    DLLEXPORT void setDestructor(q_destructor_t m);

    //! sets the builtin destructor method for the class with the external calling convention
    /** you only need to implement destructor methods if the destructor should destroy the object
        before the reference count reaches zero.
        @param ptr user-defined data that will be passed to the destructor when it's called
        @param m the destructor method to run
        @code
        // the actual function can be declared with the class to be expected as the private data as follows:
        static void AL_destructor(const QoreClass& thisclass, const void* ptr, QoreObject* self, QoreAutoLock* al, ExceptionSink* xsink);
        ...
        // and then casted to (q_external_destructor_t) in the setDestructor call:
        QC_AutoLock->setDestructor((q_external_destructor_t)AL_destructor);
        @endcode
    */
    DLLEXPORT void setDestructor(const void* ptr, q_external_destructor_t m);

    //! keeps the private data of the class with an object until all the destructors of the object have run
    /** By default, the private data of a builtin class without a destructor of its own is released when the turn of
        the class comes in the destruction of an object (as the most derived class, or as a base class of the
        object's class); the destructors of the classes that run after it, such as the destructors of the base classes
        of the class, then cannot call the methods of the class that need its private data: such a call raises an
        \c OBJECT-ALREADY-DELETED exception.

        With this flag, the private data of the class is not released then: it stays with the object while every
        destructor of the object runs, so that the destructor of a base class can call a method of the class (for
        example a method of the class that overrides a method of the base class), and is released with the rest of the
        object's private data once all the destructors have run (and the object has been marked deleted): the
        object's reference to it is released by the thread that destroys the object and into the same ExceptionSink,
        also when a destructor raises an exception (as for any private data, if another thread still holds a reference
        to it, for example in a call of a method of the object that is still running, it is destroyed when that thread
        releases its reference).
        As before, a method of the class called on the object after it has been deleted raises an
        \c OBJECT-ALREADY-DELETED exception.

        @note
        - the flag applies only to a class without a destructor of its own: a destructor (setDestructor()) receives
          the class's private data and releases it; a debug build asserts that the class has none, also if
          setDestructor() is called after this method
        - call it when the class is created, before it is used, as for the other properties of a class
        - copies of the class (in other Programs) keep the flag
        - the private data is released after the destructors, outside the scope that the destructors run in: the
          object's sandbox context (its sandbox provenance), the deferral of thread cancellation for trusted
          destructors and the count of the destructors running in the thread (which bounds the deletions deferred
          while they run) do not apply to its release, which happens in the same setting as the release of the
          object's member values; a module whose release of the private data could run code that is checked against
          the sandbox or could reach a thread cancellation point must not rely on that scope
        - the private data of the class is released after the private data of each base class whose destructor
          runs, and together with the private data of each base class whose destructor does not run (the base class
          has this flag too, its destructor is skipped, or the construction of the object fails), in no defined
          order; the release of the class's private data must therefore not use the private data of its base classes
        - if the private data inherits AbstractDestructorPrivateData, its objectReleased() is called at every deletion
          of an object of the class, before the private data is released

        @see the feature macro \c _QORE_HAS_RELEASE_PRIVATE_DATA_AFTER_DESTRUCTORS

        @since %Qore 3.0
    */
    DLLEXPORT void setReleasePrivateDataAfterDestructors();

    //! makes the builtin constructors of the class run the constructors of its base classes themselves
    /** By default, the constructors of the base classes of a builtin class run without arguments before a builtin
        constructor of the class is called.  With this flag, they do not: the builtin constructor runs them itself
        with QoreObject::execBaseClassConstructors(), which can give arguments to the constructor of one of the base
        classes, as the base class argument list of a constructor of a %Qore class does (<tt>: Base(args)</tt>).

        A builtin constructor of the class must call QoreObject::execBaseClassConstructors() exactly once for the
        object that it constructs, unless it raises an exception (also if the class has no base classes: the call runs
        nothing then): if it returns without an exception and without having called it, or after the call failed
        (if it cleared the exception of the call), a \c BASE-CLASS-CONSTRUCTOR-ERROR exception is raised and the
        construction fails (the object is released without running any destructor), so that no object is left whose
        base classes were not constructed.

        @return 0 if the flag was set, -1 if it was refused: a constructor has been added to the class already (call
        this before adding its constructors, which are made for a class with the flag), the class has been published
        already (QoreNamespace::addSystemClass(), finalizeBuiltinWithoutRegistration()), it is a class in a namespace
        (such as a copy of a class made by Program::importClass()) or one that other threads can reach, or it is a
        %Qore class (a class of a Program); a debug build asserts in each case; a class created with <tt>new QoreClass()</tt> is a
        builtin class afterwards, as when a builtin member is added to it

        @note
        - call it when the class is created, before its constructors are added and before it is published; copies of
          the class (in other Programs) keep the flag
        - the flag applies to the builtin constructors of the class only: if the class has no constructor, the
          constructors of its base classes run as for any class without a constructor; the constructors of a %Qore
          subclass of the class are not affected, and the base class argument list of such a constructor can give
          arguments to a base class of the class (see QoreObject::execBaseClassConstructors())
        - the constructors of the base classes run when the builtin constructor calls
          QoreObject::execBaseClassConstructors(): code of the constructor that runs before that call must not use
          the base classes of the object (their private data and members are not set yet)

        @par Example:
        @code{.cpp}
// the class is created by the module, before it is published
QoreClass* cls = new QoreClass("Child");
cls->addBaseClass(base_cls);
// before the constructors are added
cls->setConstructorRunsBaseClassConstructors();
cls->addConstructor(child_constructor, Public, QCF_NO_FLAGS, QDOM_DEFAULT, 1, autoTypeInfo, QORE_PARAM_NO_ARG,
    "arg");

// the constructor gives its first argument to the constructor of the base class
static void child_constructor(QoreObject* self, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> base_args(new QoreListNode(autoTypeInfo), xsink);
    base_args->push(get_param_value(args, 0).refSelf(), xsink);
    if (self->execBaseClassConstructors(base_cls, *base_args, xsink)) {
        return;
    }
    self->setPrivate(CID_CHILD, new ChildData);
}
        @endcode

        @see
        - QoreObject::execBaseClassConstructors()
        - constructorRunsBaseClassConstructors()
        - the feature macro \c _QORE_HAS_BUILTIN_BASE_CLASS_CONSTRUCTOR_ARGS

        @since %Qore 3.0
    */
    DLLEXPORT int setConstructorRunsBaseClassConstructors();

    //! returns true if the builtin constructors of the class run the constructors of its base classes themselves
    /** @see setConstructorRunsBaseClassConstructors()

        @since %Qore 3.0
    */
    DLLEXPORT bool constructorRunsBaseClassConstructors() const;

    //! adds a constructor method variant with the access specifier, additional functional domain info, and parameter type info
    DLLEXPORT void addConstructor(q_constructor_t meth, ClassAccess access = Public, int64 n_flags = QCF_NO_FLAGS, int64 n_domain = QDOM_DEFAULT, unsigned num_params = 0, ...);

    //! adds a constructor method variant with the external calling convention and includes the access specifier, additional functional domain info, and parameter type info
    /** @since %Qore 0.9
    */
    DLLEXPORT void addConstructor(const void* ptr, q_external_constructor_t meth, ClassAccess access = Public, int64 n_flags = QCF_NO_FLAGS, int64 n_domain = QDOM_DEFAULT, const type_vec_t& n_typeList = type_vec_t(), const arg_vec_t& defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t());

    //! sets the builtin constructor for system objects (ex: used as constant values)
    /** @note system constructors in a class hierarchy must call the base class constructors manually
        @param m the constructor method
    */
    DLLEXPORT void setSystemConstructor(q_system_constructor_t m);

    //! sets the builtin copy method for the class
    /** copy methods should either call QoreObject::setPrivate() or call xsink->raiseException()
        (but should not do both)
        @param m the copy method to set
        @code
        // the actual function can be declared with the class to be expected as the private data as follows:
        static void AL_copy(QoreObject* self, QoreObject* old, QoreAutoLock *m, RuntimeConfig& rc, ExceptionSink* xsink)
        ...
        // and then casted to (q_copy_t) in the addMethod call:
        QC_AutoLock->setCopy((q_copy_t)AL_copy);
        @endcode
    */
    DLLEXPORT void setCopy(q_copy_t m);

    //! sets the builtin copy method for the class using the new generic calling convention
    /** copy methods should either call QoreObject::setPrivate() or call xsink->raiseException()
        (but should not do both)
        @param ptr user-defined data that will be passed to the destructor when it's called
        @param m the copy method to set
        @code
        // the actual function can be declared with the class to be expected as the private data as follows:
        static void AL_copy(const QoreClass &thisclass, const void* ptr, QoreObject* self, QoreObject* old, QoreAutoLock *m, ExceptionSink* xsink)
        ...
        // and then casted to (q_external_copy_t) in the addMethod call:
        QC_AutoLock->setCopy((q_external_copy_t)AL_copy);
        @endcode
    */
    DLLEXPORT void setCopy(const void* ptr, q_external_copy_t m);

    //! sets the serializer method for builtin classes
    /** @param m the serializer method

        @since %Qore 0.9
    */
    DLLEXPORT void setSerializer(q_serializer_t m);

    //! sets the deserializer method for builtin classes
    /** @param m the deserializer method

        @since %Qore 0.9
    */
    DLLEXPORT void setDeserializer(q_deserializer_t m);

    //! returns the serializer method or nullptr if not present
    /** @since %Qore 0.9
    */
    DLLEXPORT q_serializer_t getSerializer() const;

    //! returns the deserializer method or nullptr if not present
    /** @since %Qore 0.9
    */
    DLLEXPORT q_deserializer_t getDeserializer() const;

    //! sets the final flag of the class
    DLLEXPORT void setFinal();

    //! sets the deprecated flag of the class
    /** A reference to a deprecated class in parsed code raises a \c deprecated parse warning

        @since %Qore 3.0
    */
    DLLEXPORT void setDeprecated();

    //! returns true if the member is private
    /**
        @param str the member name to check
        @return true if the member is private
    */
    DLLEXPORT bool isPrivateMember(const char* str) const;

    //! returns true if the member is private or public
    /**
        @param str the member name to check
        @param priv true if the member is private, false if public
        @return true if the member is private
    */
    DLLEXPORT bool isPublicOrPrivateMember(const char* str, bool& priv) const;

    //! creates a new object and executes the constructor on it and returns the new object
    /** if a Qore-language exception occurs, 0 is returned.
        @param args the arguments for the method
        @param xsink Qore-language exception information is added here

        @return the object created

        @note a call of a constructor of a class whose owning Program has been deleted is refused with \c PROGRAM-ERROR if
        any of the constructor variants has a functional domain, as a direct call is
    */
    DLLEXPORT QoreObject* execConstructor(const QoreListNode* args, ExceptionSink* xsink) const;

    //! creates a new object with explicit object type information and executes the constructor on it
    /** if a Qore-language exception occurs, 0 is returned.
        @param args the arguments for the method
        @param object_type_info the parameterized object type info to apply to the new object
        @param xsink Qore-language exception information is added here

        @return the object created

        @since %Qore 3.0

        @note a call of a constructor of a class whose owning Program has been deleted is refused with \c PROGRAM-ERROR if
        any of the constructor variants has a functional domain, as a direct call is
    */
    DLLEXPORT QoreObject* execConstructor(const QoreListNode* args, const QoreTypeInfo* object_type_info,
        ExceptionSink* xsink) const;

    //! Creates a new object and executes the constructor and returns the new object
    /** The object created will be an instance of the first argument, which may be a different class than the current
        class.

        @param obj_cls the class for the object to be returned
        @param args the arguments for the method
        @param allow_abstract if construction of abstract classes is allowed; this should only be true when called
        from an external language module where the class has been inherited and all abstract methods have been
        overridden in the subclass in the other language, otherwise allowing an abstract class to be constructed
        will result in runtime errors / core dumps
        @param xsink Qore-language exception information is added here

        @since %Qore 0.9.5

        @note a call of a constructor of a class whose owning Program has been deleted is refused with \c PROGRAM-ERROR if
        any of the constructor variants has a functional domain, as a direct call is
    */
    DLLEXPORT QoreObject* execConstructor(const QoreClass& obj_cls, const QoreListNode* args, bool allow_abstract,
        ExceptionSink* xsink) const;

    //! creates a new object and executes the constructor on it and returns the new object
    /** if a Qore-language exception occurs, 0 is returned.

        The variant is decided as if the call selected it for the arguments: its functional domains are checked
        against the options of the Program that the method call enters (the Program of the class, if it is not the
        current Program) and, for a builtin method, against those of the calling code, as in a direct call of the
        method; \c INVALID-FUNCTION-ACCESS is raised if they are not allowed.

        @param mv the constructor variant to use; must belong to a constructor method of the current class (otherwise
        \c METHOD-ERROR is raised); if nullptr, the call selects the variant for the arguments, as execConstructor() does
        @param args the arguments for the method
        @param xsink Qore-language exception information is added here

        @return the object created
    */
    DLLEXPORT QoreObject* execConstructorVariant(const QoreExternalMethodVariant* mv, const QoreListNode *args, ExceptionSink* xsink) const;

    //! creates a new "system" object for use as the value of a constant, executes the system constructor on it and returns the new object
    /** if a Qore-language exception occurs, 0 is returned
        @param code an optional code for the constructor; this parameter is here because passing a variable number of arguments requires at least one fixed parameter before the (possibly empty) list
        @return the object created
    */
    DLLEXPORT QoreObject* execSystemConstructor(int code = 0, ...) const;

    //! executes a class's "copy" method on an object and returns the new object (or 0 in the case of an exception)
    /** @param old the original object to copy
        @param xsink Qore-language exception information is added here
        @return the object created
    */
    DLLEXPORT QoreObject* execCopy(QoreObject* old, ExceptionSink* xsink) const;

    //! returns a list strings of all non-static methods in the class, the caller owns the reference count returned
    /** always returns a list; if there are no non-static methods then an empty list is returned
        @return a list strings of all non-static methods in the class, the caller owns the reference count returned
    */
    DLLEXPORT QoreListNode* getMethodList() const;

    //! returns a list strings of all static methods in the class, the caller owns the reference count returned
    /** always returns a list; if there are no static methods then an empty list is returned
        @return a list strings of all static methods in the class, the caller owns the reference count returned
    */
    DLLEXPORT QoreListNode* getStaticMethodList() const;

    //! returns a pointer to the QoreClass object representing the class ID passed if it exists in the class hierarchy
    /** if the class ID is equal to the current class or is a base class
        of the current class, the appropriate QoreClass pointer will be
        returned.  Do not delete or change the QoreClass* returned if
        non-null.

        @param cid the class ID of the QoreClass to find

        @return a pointer to the QoreClass object representing the class ID passed if it exists in the class hierarchy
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

    //! returns a pointer to the QoreClass object representing the class ID passed if it exists in the class hierarchy and sets a flag indicating if it's privately inherited or not
    /** if the class is equal to the current class or is a base class
        of the current class, the appropriate QoreClass pointer will be
        returned.

        @param qc the class to check the hierarchy for
        @param priv a flag indicating if the class is privately inherited or not

        @return a pointer to the QoreClass object corresponding to the class passed if it exists in the class hierarchy; in the case that the passed class is from a different QoreProgram object, the value returned could be a different pointer to the qc parameter passed
    */
    DLLEXPORT const QoreClass* getClass(const QoreClass& qc, bool& priv) const;

    //! returns the number of non-static methods in this class (user and builtin)
    DLLEXPORT int numMethods() const;

    //! returns the number of static methods in this class (user and builtin)
    DLLEXPORT int numStaticMethods() const;

    //! returns the number of non-static user methods in this class
    DLLEXPORT int numUserMethods() const;

    //! returns the number of static user methods in this class
    DLLEXPORT int numStaticUserMethods() const;

    //! returns true if the class implements a copy method
    DLLEXPORT bool hasCopy() const;

    //! returns the class ID of this class
    DLLEXPORT qore_classid_t getID() const;

    //! returns true if the class is a builtin class
    DLLEXPORT bool isSystem() const;

    //! returns true if the class has its module public flag set
    /** @since %Qore 0.9
    */
    DLLEXPORT bool isModulePublic() const;

    //! returns true if the class has at least one unimplemented abstract method variant
    /** @since %Qore 0.9
    */
    DLLEXPORT bool isAbstract() const;

    //! returns true if the class is final
    /** @since %Qore 0.9
    */
    DLLEXPORT bool isFinal() const;

    //! returns true if the class is deprecated
    /** @since %Qore 3.0
    */
    DLLEXPORT bool isDeprecated() const;

    //! returns true if the class has been injected as a dependency injection
    /** @since %Qore 0.9
    */
    DLLEXPORT bool isInjected() const;

    //! returns true if the class is a pseudo class
    /** @since %Qore 0.9
    */
    DLLEXPORT bool isPseudoClass() const;

    //! returns the class pointer for any injection target class if this class was injected, otherwise nullptr
    /** @return the class pointer for any injection target class if this class was injected, otherwise nullptr

        @since %Qore 1.0.3
    */
    DLLEXPORT QoreClass* getInjectedAsClass();

    //! returns the class pointer for any injection target class if this class was injected, otherwise nullptr
    /** @return the class pointer for any injection target class if this class was injected, otherwise nullptr

        @since %Qore 1.0.3
    */
    DLLEXPORT const QoreClass* getInjectedAsClass() const;

    //! returns a pseudo-classes base type
    /** if the class is not a pseudo-class, or is the default pseudo-class taking any value, then -1 is returned

        @since %Qore 0.9
    */
    DLLEXPORT qore_type_t getPseudoClassType() const;

    //! evaluates a pseudo-method on a pseudo-class
    /** The current class must be a pseudo-class or the call with abort in debug builds and crash in non-debug builds

        @since %Qore 0.9
    */
    DLLEXPORT QoreValue evalPseudoMethod(const QoreValue n, const char* nme, const QoreListNode* args, ExceptionSink* xsink) const;

    //! evaluates a pseudo-method on a pseudo-class
    /** The current class must be a pseudo-class or the call with abort in debug builds and crash in non-debug builds

        The method and variant arguments must belong to the class

        @param m the method to call; must be non-nullptr and must belong to the class
        @param variant may be nullptr meanin that the variant is matched in the call
        @param n the value to use for the call
        @param args call arguments, if any (may be nullptr)
        @param xsink Qore-language exception info is stored here; \c METHOD-ERROR is raised if this class or \a m is not
        a pseudo-method or if \a variant does not belong to \a m

        @return the return value of the call

        @since %Qore 0.9
    */
    DLLEXPORT QoreValue evalPseudoMethod(const QoreMethod* m, const QoreExternalMethodVariant* variant, const QoreValue n, const QoreListNode* args, ExceptionSink* xsink) const;

    //! marks the class as a builtin class
    /** Also clears the class's source Program: a builtin class is shared by every Program that imports the
        module defining it, so the Program that happened to be current when the class was created does not own
        it, and retaining it would make every method call on the class switch the runtime Program context into
        that unrelated Program.  A module that deliberately binds a builtin class to a Program must therefore
        assign it after this call - which is what QoreBuiltinClass(QoreProgram*, const char*, const char*,
        int64) does.  The reference that the class holds on the Program that it clears is released (qore#7890).
    */
    DLLEXPORT void setSystem();

    //! Registers a callback for assignments and removals of undeclared members
    /** Register during builtin class initialization, before publishing the class. The callback is inherited
        by subclasses; a subclass's own callback takes precedence, otherwise the first inherited gate wins.
        Declared members, including private members, retain their normal storage and access checks.

        Plain assignment calls the gate without first reading the member. Compound and nested assignments
        read through memberGate(), modify a temporary with normal copy-on-write rules, then call the gate.
        The read/modify/write sequence is not atomic; modules must provide synchronization when needed.

        @param gate callback; nullptr disables this class's own gate before initialization
        @throw none
        @note The callback must not be changed after class initialization. It runs without Qore lvalue locks.
        @par Example
        @code{.cpp}
        // A proxy for an external record stores dynamic fields outside the Qore object.
        record_class->setMemberWriteGate(write_record_field);
        @endcode
        @since %Qore 3.0
    */
    DLLEXPORT void setMemberWriteGate(q_member_write_gate_t gate);

    //! Returns whether this class has an external member write gate
    /** @return true if this class or an initialized base supplies a gate
        @throw none
        @since %Qore 3.0
    */
    DLLEXPORT bool hasMemberWriteGate() const;

    //! Registers the check of the external builtin variants of the class with QCF_CONDITIONAL_ACCESS
    /** The run-time variant search calls the check for each variant of the class with QCF_CONDITIONAL_ACCESS that it
        considers, with the variant's \c ptr (see QoreClass::addMethod(), addConstMethod(), addStaticMethod() and
        addConstructor() with a \c ptr argument); a variant that the check refuses is not selected while another
        variant matches the call, and is called only if no other variant matches it, so that the module raises its own
        error.  Because the check runs at each run-time search, a variant becomes selectable as soon as the check
        accepts it.  The parse-time searches leave a call that they would commit to a variant with the flag to the
        run-time search.  Variants without the flag are never checked and pay nothing for it.

        @param f the check; nullptr removes it, and then every variant of the class with the flag can be called

        @note the check is called from any thread, concurrently, without any %Qore lock held: it must be thread safe
        and cheap, must not call %Qore code, and must not raise an exception (one that escapes a check without an
        exception specification is caught, and the variant is taken as one that cannot be called now; a check
        declared \c noexcept that throws terminates the process; see @ref q_external_variant_callable_t).  A variant is
        checked with the check of the class that it was added to: the variants of a subclass with the subclass's
        check, and the variants that a copy of the class shares with the class with the class's check (a copy made
        after the check was registered has it too, for the variants added to the copy).  Register it before the class
        is used, normally when the class is created; registering it later is safe, but a search running concurrently
        may still use the previous check

        @par Example
        @code{.cpp}
        static bool java_member_callable(const QoreClass& qc, const void* ptr) {
            return static_cast<const JavaMember*>(ptr)->isAccessibleNow();
        }
        // ...
        qc->addMethod(member, "add", exec_java_method, Public, QCF_CONDITIONAL_ACCESS, QDOM_DEFAULT,
            bigIntTypeInfo, {bigIntTypeInfo}, {QoreValue()}, {"l"});
        qc->setVariantCallableCheck(java_member_callable);
        @endcode

        @since %Qore 3.0
    */
    DLLEXPORT void setVariantCallableCheck(q_external_variant_callable_t f);

    //! Registers the object-aware check of the external builtin variants of the class with QCF_CONDITIONAL_ACCESS
    /** As setVariantCallableCheck(), but the check also gets the object that the call is made for, so that a module
        whose answer depends on the object (for example on the Program that the object belongs to, whose state the
        module's call of the variant uses) can give it for each object; while it is registered, the check that
        setVariantCallableCheck() registered is not called for the variants of the class

        @param f the check; nullptr removes it, and then the check of setVariantCallableCheck(), if any, is called

        @note the same rules as for setVariantCallableCheck() apply (see @ref q_external_variant_callable_object_t)

        @since %Qore 3.0
    */
    DLLEXPORT void setVariantCallableObjectCheck(q_external_variant_callable_object_t f);

    //! returns true if the class implements or inherits a "memberGate" method
    DLLEXPORT bool hasMemberGate() const;

    //! returns true if the class implements or inherits a "methodGate" method
    DLLEXPORT bool hasMethodGate() const;

    //! returns true if the class implements or inherits a "memberNotification" method
    DLLEXPORT bool hasMemberNotification() const;

    //! returns the functional domain of the class
    /** @since %Qore 0.9
    */
    DLLEXPORT int64 getDomain() const;

    //! Sets the restriction classes that the runtime of the class's uncontrolled-API builtins enforces (qore#7832)
    /** Overrides the default of the class (the declaration of the module whose init function created it, see
        qore_module_declare_enforced_domains(), or 0): code restricted from a class of
        @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS that the class's runtime does not enforce is refused the class
        and its methods of the @ref QDOM_UNCONTROLLED_API domain, as with \c PO_NO_UNCONTROLLED_APIS.  A class that a
        module creates outside its init function (the Java classes of jni, the Python classes of python) calls it
        explicitly, before the class is added to a namespace and before any object of the class is created (the call
        returns -1 only once the class is in a namespace, so a class that is never added to one must set it before its
        first object).  0 is allowed; the refusal follows the value set.

        A builtin method that another module adds to the class in its own module context (its init function) is that
        module's code: it enforces what that module declared, at most what the class enforces.  A module must not add
        methods to another module's class outside a module context (at run time): such a method, and the copy method
        and destructor of the class, are judged by the class.

        The value belongs to the class's shared private data: the copies of the class (QoreClass(const QoreClass&),
        copy(), the copy of a class imported into another Program) keep it, and it is set for them all.  A class that
        inherits the class is refused what the class is refused, in addition to what its own runtime does not enforce.

        @param domains bits of @ref QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS only

        @return 0 for success, -1 if the class has been added to a namespace or \a domains has other bits (nothing is
        changed)

        @since %Qore 3.0 (module API 2.4)
    */
    DLLEXPORT int setEnforcedDomains(int64 domains);

    //! Returns the restriction classes that the runtime of the class's uncontrolled-API builtins enforces (qore#7832)
    /** @see setEnforcedDomains()

        @since %Qore 3.0 (module API 2.4)
    */
    DLLEXPORT int64 getEnforcedDomains() const;

    //! returns the class name
    DLLEXPORT const char* getName() const;

    //! finds a normal (non-static) method in the class hierarchy
    /** @note used at run-time: will not return inaccessible methods

        @note the normal methods of a class whose owning Program has been deleted are still found, for the objects of
        the class that outlive the Program: a call of one is refused with \c PROGRAM-ERROR (QoreMethod::execManaged())

        @see findLocalMethod()
    */
    DLLEXPORT const QoreMethod* findMethod(const char* nme) const;

    //! finds a static method in the class hierarchy
    /** @note used at run-time: will not return inaccessible methods

        @note returns nullptr for a class whose owning Program has been deleted (since %Qore 3.0)

        @see findLocalStaticMethod()
    */
    DLLEXPORT const QoreMethod* findStaticMethod(const char* nme) const;

    //! finds a normal (non-static) method in the class hierarchy at runtime and sets the access code
    /** @note used at run-time: will not return inaccessible methods

        @note the normal methods of a class whose owning Program has been deleted are still found, for the objects of
        the class that outlive the Program: a call of one is refused with \c PROGRAM-ERROR (QoreMethod::execManaged())

        @see findLocalMethod()
    */
    DLLEXPORT const QoreMethod* findMethod(const char* nme, ClassAccess& access) const;

    //! finds a static method in the class hierarchy and sets the priv flag if it's a private method or not
    /** @note used at run-time: will not return inaccessible methods

        @note returns nullptr for a class whose owning Program has been deleted (since %Qore 3.0)

        @see findLocalStaticMethod()
    */
    DLLEXPORT const QoreMethod* findStaticMethod(const char* nme, ClassAccess& access) const;

    //! finds a normal (non-static) method in the class hierarchy
    /** @param name the name of the method

        @returns a pointer to the method found, or nullptr if no such method exists in the class
    */
    DLLEXPORT const QoreMethod* findLocalMethod(const char* name) const;

    //! finds a static method in the class hierarchy
    /** @param name the name of the method

        @returns a pointer to the method found, or nullptr if no such method exists in the class
    */
    DLLEXPORT const QoreMethod* findLocalStaticMethod(const char* name) const;

    //! make a builtin class a child of another builtin class
    /** the xargs argument must not be used; before qore supported function overloading, base class arguments could be given here
        @param qc the base class to add
    */
    DLLEXPORT void addBuiltinBaseClass(QoreClass* qc);

    //! make a builtin class a child of another builtin class and ensures that the given class's private data will be used in all class methods
    /** In the case this function is used, objects of this class cannot have
        private data saved against the class ID.
        @param qc the base class to add
    */
    DLLEXPORT void addDefaultBuiltinBaseClass(QoreClass* qc);

    //! sets "virtual" base class for a class, meaning that the base class data is appropriate for use in the subclass builtin methods
    /** this method adds a base class placeholder for a subclass - where the subclass's private data
        object is actually a subclass of the parent class and all methods are virtual, so the
        base class's constructor, destructor, and copy constructor will never be run and the base
        class methods will be passed a pointer to the subclass's data
        @param qc the base class to add
    */
    DLLEXPORT void addBuiltinVirtualBaseClass(QoreClass* qc);

    //! sets a parameterized virtual base class mapping for a generic builtin class
    /** @param typeInfo a parameterized class type info whose base class is the virtual base class to add

        @since %Qore 3.0
    */
    DLLEXPORT void addParameterizedBuiltinVirtualBaseClass(const QoreTypeInfo* typeInfo);

    //! Adds a base class to the current class
    /** @param qc the class to add
        @param virt if the base class is "virtual", meaning that the current class's binary object is also compatible
        with this base class's data (meaning that the base class's private data object is also a base class of this
        class's private data object)
    */
    DLLEXPORT void addBaseClass(QoreClass* qc, bool virt = false);

    //! Adds a base class to the current class with an explicit access level
    /** @param qc the class to add
        @param access the access level for the base class (Public, Private, or Internal)
        @param virt if the base class is "virtual", meaning that the current class's binary object is also compatible
        with this base class's data (meaning that the base class's private data object is also a base class of this
        class's private data object)

        @since %Qore 3.0
    */
    DLLEXPORT void addBaseClass(QoreClass* qc, ClassAccess access, bool virt = false);

    //! initializes a builtin class after all base classes have been added
    /** Call this after all base classes are set up but before any operation that may trigger recursive
        class loading (e.g., method type resolution).  It initializes the class and its builtin parent classes
        that are not initialized yet, and marks the class's own list of base classes as complete: no base class
        may be added to the class after this call.  Registering the class in a namespace with
        QoreNamespace::addSystemClass() marks it complete too.

        A subclass can be created and can inherit this class before this call (when the creation of one of this
        class's base classes creates the subclass, as with classes created lazily from another language).  Such a
        subclass is completed when the ancestry of this class is complete: when this function (or
        QoreNamespace::addSystemClass()) has been called for the class and the ancestries of all of its parent
        classes are complete.  Then the list of ancestors of the subclass is built again as a build from scratch
        builds it, with the ancestors that this class got afterwards; until then the subclass has only the
        ancestors that this class had when the subclass inherited it.

        The members that the subclass derives from this class are completed later, when this class is finalized:
        registered with QoreNamespace::addSystemClass(), or finalized with finalizeBuiltinWithoutRegistration() if it
        is not registered (not by this call: a module can add methods and members to this class between the two, as
        the \c jni module does), and when the members of all of its parent classes are complete.  The members of the
        subclass are then built again with the members of the ancestors that this class got afterwards and the
        members that this class got itself, with a new member initialization list, so that its objects initialize
        them and find them by name; an import copy of the subclass made before then (Program::importClass()) is
        completed in the same way.  Until then the subclass has the members that this class had itself when the
        subclass was registered; an object of the subclass created before then keeps the members that it was created
        with: the members that the subclass gets afterwards were not initialized in it (reading one gives no value,
        and one can be assigned); the initialization of the subclass does not resolve the members of this class while
        its base classes are still being added (they are resolved when it is finalized).

        No object of the subclass may be created before the ancestry of this class is complete: the virtual flags
        of the ancestors of the subclass can change when its list is built again (when an ancestor is reached
        through a virtual and a non-virtual path), and the destructors that run for an object would then not match
        the constructors that ran for it.  This class, whose base classes and methods are still being added, is not
        safe to use from other threads before it is finalized, nor is the subclass, whose lookups reach it: the
        module that creates the classes must not let other threads use them before then.  Only the list of
        ancestors of the subclass and its members (with its member initialization list) can be read by other
        threads while they are completed (a reader keeps reading the members that it found, which are kept until the
        class is destroyed).

        If this function is never called for this class (and it is never registered in a namespace), the ancestry of
        this class and of its subclasses is never complete: the subclasses keep the ancestors that they have, and
        the subclasses made of them later are registered with them as well (each base class added to such a
        subclass takes a global lock, and a subclass parsed from Qore code inheriting one of them always uses the
        slower lookup of its hierarchy).

        Only a class created as a QoreBuiltinClass can be a parent class whose base classes are still being added:
        a class created as a QoreClass (and made a system class with setSystem()) is considered to have all its
        base classes when it is created, so its subclasses are not completed when it gets more (they rely on
        rescanParents()); but a QoreClass that inherits a QoreBuiltinClass whose ancestry is not complete is
        completed like any other subclass.

        The abstract methods of this class are merged into the subclass for the first time when it is completed, and
        resolved, so that the subclass is abstract if this class is, and not abstract if this class implements the
        abstract methods of its parent classes; the initialization of the subclass does not initialize this class
        while its base classes are still being added (it is initialized by this call).  A subclass that is not
        published yet (registered in a namespace) is resolved as it resolved its own abstract methods (with
        runtimeResolveAbstractMethods() if it was called for the subclass), which can add methods to it and rebuild
        the inheritance lists of its methods.  A published subclass, whose methods other threads can look up and call
        meanwhile (also one that is not registered itself, but whose own subclass is published), changes only its
        abstract methods, which are replaced as a whole under a lock of the library that
        their readers (such as the check made when an object is created, and isAbstract()) take until the subclass is
        complete: method lookups and calls are not affected.  An abstract method of this class that another parent
        class of the subclass implements is resolved if a call of the method on an object of the subclass reaches the
        implementation with the access that a method created in the subclass would give it (that of the abstract
        declaration when the subclass does not reach the implementing class publicly, qore#7277); otherwise (the
        lookup of the method by name finds a method that has only the abstract declaration first, or the call reaches
        the implementation only through a private inheritance), it stays abstract in the published subclass, as only
        a method created in the subclass would reach it (qore#7702).

        Limits: a class that is closed with this call but never finalized (registered, or finalized with
        finalizeBuiltinWithoutRegistration()) never completes the members and abstract methods of its subclasses
        (they keep what they have); a subclass parsed from %Qore code (or imported from compiled code) while this class is not complete
        gets only the completion of its list of ancestors, and is checked against the abstract methods that the
        builtin subclasses have then; the inheritance lists of the methods of a published subclass do not get the
        methods that the ancestors of this class get afterwards (qore#7703); a member gate or member write gate that this class gets
        after a subclass inherited it is not inherited by the subclass; a QoreClass (not a QoreBuiltinClass) that
        inherits this class is completed like a builtin subclass, but its own subclasses registered before it are
        not.

        Safe to call multiple times: once the ancestry of the class is complete, subsequent calls do nothing; while
        it is not (the class is registered with a parent class whose ancestry is not complete), each call takes a
        global lock, and a class that is closed but not complete and has no such parent class (after a completion
        that failed with an exception, or when its last such parent class was deleted directly, which leaves it
        unregistered) is completed again.

        @since %Qore 3.0
    */
    DLLEXPORT void initializeBuiltin();

    //! finalizes a builtin class that is not registered in a namespace, as QoreNamespace::addSystemClass() does
    /** Call this for a class whose base classes, methods and members have all been added (after initializeBuiltin()
        and after the methods and members are added) when the class is not registered in a namespace with
        QoreNamespace::addSystemClass(), for example when a module abandons a class that it created because another
        class of the same name was created meanwhile, and subclasses of it may have been created before it was
        complete (see initializeBuiltin()): the class is finalized as addSystemClass() finalizes it (its members are
        resolved and frozen, its member initialization list is built) without being added to a namespace, and the
        subclasses that inherited it before it was complete get its members and those of its later ancestors.
        Without this call (or addSystemClass()), such subclasses never get them.

        As addSystemClass() does, the class is made a system class with setSystem(): it has no source Program
        afterwards.  The dependency reference to the Program that the class was created for, if it was created with
        QoreBuiltinClass(QoreProgram*, const char*, const char*, int64), is released (an abandoned class is
        referenced by its subclasses until they are destroyed, and would otherwise keep the memory of the Program
        until then).

        Calling it again, or registering the class with QoreNamespace::addSystemClass() afterwards, does not
        finalize the class again (nor release anything again).  The signature of the class is made with the namespace
        path of the path that the class was created with (the part before the class name, without a leading \c "::",
        as QoreNamespace::addSystemClass() names the namespace that it adds the class to).

        @see _QORE_HAS_QORECLASS_FINALIZE_WITHOUT_REGISTRATION

        @since %Qore 3.0
    */
    DLLEXPORT void finalizeBuiltinWithoutRegistration();

    //! call this function if your builtin class requires *all* methods (except the constructor) to be run in an RMutex lock
    /** use this for classes that require exclusive access to the private data in all functions
    */
    DLLEXPORT void setSynchronousClass();

    //! returns a const pointer to the QoreMethod object of the constuctor method, if any is set
    /** executes in constant time
        @return a const pointer to the QoreMethod object of the constuctor method, if any is set
    */
    DLLEXPORT const QoreMethod* getConstructor() const;

    //! returns a const pointer to the QoreMethod object of the constuctor method, if any is set
    /** executes in constant time
        @return a const pointer to the QoreMethod object of the constuctor method, if any is set
    */
    DLLEXPORT const QoreMethod* getSystemConstructor() const;

    //! returns a const pointer to the QoreMethod object of the constructor method, if any is set
    /** executes in constant time
        @return a const pointer to the QoreMethod object of the constructor method, if any is set
    */
    DLLEXPORT const QoreMethod* getDestructor() const;

    //! returns a const pointer to the QoreMethod object of the destructor method, if any is set
    /** executes in constant time
        @return a const pointer to the QoreMethod object of the destructor method, if any is set
    */
    DLLEXPORT const QoreMethod* getCopyMethod() const;

    //! returns a const pointer to the QoreMethod object of the memberGate method, if any is set
    /** executes in constant time; the method is the class's own or one that the class inherits from a parent class
        @return a const pointer to the QoreMethod object of the memberGate method, if any is set
    */
    DLLEXPORT const QoreMethod* getMemberGateMethod() const;

    //! returns a const pointer to the QoreMethod object of the methodGate method, if any is set
    /** executes in constant time; the method is the class's own or one that the class inherits from a parent class
        @return a const pointer to the QoreMethod object of the methodGate method, if any is set
    */
    DLLEXPORT const QoreMethod* getMethodGate() const;

    //! returns a const pointer to the QoreMethod object of the memberNotification method, if any is set
    /** executes in constant time; the method is the class's own or one that the class inherits from a parent class
        @return a const pointer to the QoreMethod object of the memberNotification method, if any is set
    */
    DLLEXPORT const QoreMethod* getMemberNotificationMethod() const;

    //! returns the type information structure for this class
    DLLEXPORT const QoreTypeInfo* getTypeInfo() const;

    //! returns the parameterized type information structure for this class and the given type arguments
    DLLEXPORT const QoreTypeInfo* getTypeInfo(const std::vector<const QoreTypeInfo*>& args,
            bool or_nothing = false) const;

    //! adds a formal type parameter to this class
    /** @param name the formal type parameter name

        @since %Qore 3.0
    */
    DLLEXPORT void addTypeParameter(const char* name);

    //! adds a formal type parameter to this class with a default type
    /** @param name the formal type parameter name
        @param default_type the default type argument used when the type argument is omitted

        @since %Qore 3.0
    */
    DLLEXPORT void addTypeParameter(const char* name, const char* default_type);

    //! adds a formal type parameter to this class with an optional default type and bound
    /** @param name the formal type parameter name
        @param default_type the default type argument used when the type argument is omitted, or nullptr
        @param bound_type the upper bound type that type arguments must satisfy, or nullptr

        @since %Qore 3.0
    */
    DLLEXPORT void addTypeParameter(const char* name, const char* default_type, const char* bound_type);

    //! enables legacy raw generic compatibility behavior for migrated builtin classes
    /** @param raw_accepts_parameterized when true, raw annotations accept parameterized instances
        @param raw_construction_defaults_to_auto when true, raw construction creates the explicit auto instantiation

        @since %Qore 3.0
    */
    DLLEXPORT void setLegacyRawGenericCompatibility(bool raw_accepts_parameterized = true,
            bool raw_construction_defaults_to_auto = true);

    //! returns true if this class declares formal type parameters
    DLLEXPORT bool hasTypeParameters() const;

    //! returns the number of formal type parameters declared by this class
    DLLEXPORT size_t getTypeParameterCount() const;

    //! returns the number of formal type parameters that do not have defaults
    /** @since %Qore 3.0
    */
    DLLEXPORT size_t getTypeParameterRequiredCount() const;

    //! returns the name of the formal type parameter at the given index or nullptr if the index is invalid
    /** @param index the zero-based type parameter index

        @return the formal type parameter name or nullptr if the index is invalid

        @since %Qore 3.0
    */
    DLLEXPORT const char* getTypeParameterName(size_t index) const;

    //! returns the default type for the formal type parameter at the given index, if any
    /** @param index the zero-based type parameter index

        @return the default type argument string or nullptr if the parameter has no default or the index is invalid

        @since %Qore 3.0
    */
    DLLEXPORT const char* getTypeParameterDefaultType(size_t index) const;

    //! returns the bound type for the formal type parameter at the given index, if any
    /** @param index the zero-based type parameter index

        @return the bound type string or nullptr if the parameter has no bound or the index is invalid

        @since %Qore 3.0
    */
    DLLEXPORT const char* getTypeParameterBoundType(size_t index) const;

    //! returns the "or nothing" type information structure for this class
    DLLEXPORT const QoreTypeInfo* getOrNothingTypeInfo() const;

    //! adds a member
    /** The class takes the reference of \a initial_value also if the addition is refused, and releases it then.

        @deprecated use addMember(const char*, ClassAccess, const QoreTypeInfo*, QoreValue, ExceptionSink*), which
        reports a refused addition to the caller; this form reports it on the standard error output
    */
    DLLEXPORT void addMember(const char* mem, ClassAccess access, const QoreTypeInfo* n_typeInfo, QoreValue initial_value = QoreValue());

    //! adds a member, unless code in other threads can already reach the class
    /** A member can be added until code in other threads can reach the class: until the class is committed into a
        namespace (QoreNamespace::addSystemClass()), or, for a class that a module commits during its initialization,
        until the initialization returns; from then on other threads can read the class's members without a lock, and
        the addition is refused.

        @param mem the name of the member; must not already be declared in the class
        @param access the access of the member
        @param n_typeInfo the type of the member
        @param initial_value the initial value of the member; the class takes its reference in every case, and
        releases it if the member is not added
        @param xsink for the exception if the member cannot be added

        @return 0 if the member was added, -1 if not (an exception was raised)

        @throw CLASS-MEMBER-ADD-ERROR code in other threads can already reach the class

        @since %Qore 3.0
    */
    DLLEXPORT int addMember(const char* mem, ClassAccess access, const QoreTypeInfo* n_typeInfo, QoreValue initial_value,
            ExceptionSink* xsink);

    //! Adds a declared member whose value is read from and written to external storage owned by the module
    /** Use this instead of addMember() when the member mirrors a value owned by the module (such as a field of an
        object of a foreign runtime) that can change independently of %Qore code; a member holding a copy of such a
        value silently diverges from it.  This is the counterpart for normal members of
        addBuiltinStaticVarWithAccessors().

        The member is declared with its type and access, as with addMember(), so parse-time type checks and
        reflection see it, and it is accessible as any other member; however the object holds no value for it, so it
        is never initialized when an object is created.  In every execution mode:
        - every read calls \a get (outside the class, inside it, and through \c self);
        - every assignment, including compound and nested assignments such as <tt>obj.m += 1</tt> or
          <tt>obj.m.key = 1</tt>, calls \a set once the assignment is complete; an operation that needs the previous
          value reads it first with \a get;
        - \c remove and \c delete read the value with \a get and then call \a set with \c NOTHING; \c delete then
          deletes the value as for any other member.

        The member's private data is the data that the object holds for this class (see QoreObject::setPrivate());
        a read or write of an object without it raises an exception.

        @param name the name of the member; must not already be declared in the class
        @param access the access of the member
        @param typeInfo the type of the member; an assigned value is checked against it before \a set is called, and
        a value returned by \a get is checked against it as an assigned value would be
        @param get called to read the member's value; must return a new reference
        @param set called with the value assigned
        @param ptr module data passed to \a get and \a set
        @param del called with \a ptr when the last class declaring or inheriting the member is destroyed, to release
        the module data

        @deprecated use the form with an ExceptionSink* argument, which reports a refused addition to the caller; this
        form reports it on the standard error output

        @note
        - can be called until code in other threads can reach the class: before the class is committed into a
          namespace, or, for a class that a module commits during its initialization, until the initialization
          returns (as module-jni adds the fields of Java classes); from then on the addition is refused
          (\c CLASS-MEMBER-ADD-ERROR), as other threads read the class's members without a lock
        - %Qore serializes neither the accessors nor a read-modify-write of the member (such as <tt>obj.m++</tt>),
          since the value is not held by the object; the module must make its own storage safe for concurrent access
        - since the object holds no value for the member, it is not part of the object's member data: it is not
          returned by the object's keys, hash conversions, iteration or serialization, and it is not copied with the
          object; QoreObject::getMemberValueNoMethod() returns no value for it, while
          QoreObject::getReferencedMemberNoMethod(), QoreObject::evalMember() and QoreObject::setValue() call the
          accessors

        @par Example
        @code{.cpp}
// a Java instance field read and written through the Java object held in the private data
cls->addBuiltinMemberWithAccessors("count", Public, bigIntOrNothingTypeInfo, java_field_get, java_field_set,
    field, java_field_del);
        @endcode

        @since %Qore 3.0
    */
    DLLEXPORT void addBuiltinMemberWithAccessors(const char* name, ClassAccess access, const QoreTypeInfo* typeInfo,
            q_member_get_t get, q_member_set_t set, const void* ptr = nullptr, q_member_del_t del = nullptr);

    //! Adds a declared member held in external storage, unless code in other threads can already reach the class
    /** As addBuiltinMemberWithAccessors(const char*, ClassAccess, const QoreTypeInfo*, q_member_get_t,
        q_member_set_t, const void*, q_member_del_t), but a refused addition is raised in \a xsink

        @param name the name of the member; must not already be declared in the class
        @param access the access of the member
        @param typeInfo the type of the member
        @param get called to read the member's value; must return a new reference
        @param set called with the value assigned
        @param ptr module data passed to \a get and \a set; released with \a del also if the member is not added
        @param del called with \a ptr when the last class declaring or inheriting the member is destroyed, or at once
        if the member is not added
        @param xsink for the exception if the member cannot be added

        @return 0 if the member was added, -1 if not (an exception was raised)

        @throw CLASS-MEMBER-ADD-ERROR code in other threads can already reach the class

        @since %Qore 3.0
    */
    DLLEXPORT int addBuiltinMemberWithAccessors(const char* name, ClassAccess access, const QoreTypeInfo* typeInfo,
            q_member_get_t get, q_member_set_t set, const void* ptr, q_member_del_t del, ExceptionSink* xsink);

    //! sets a pointer to user-specific data in the class
    /** @deprecated use setManagedUserData(AbstractQoreClassUserData*) instead
    */
    DLLEXPORT void setUserData(const void* ptr);

    //! retrieves the user-specific data pointer
    /** @deprecated use getManagedUserData() instead
    */
    DLLEXPORT const void* getUserData() const;

    //! sets a pointer to user-specific data in the class
    /** @since %Qore 0.8.13
    */
    DLLEXPORT void setManagedUserData(AbstractQoreClassUserData* cud);

    //! retrieves the user-specific data pointer
    /** @since %Qore 0.8.13
    */
    DLLEXPORT AbstractQoreClassUserData* getManagedUserData() const;

    //! retrieves the user-specific data pointer
    /** @since %Qore 0.8.13
    */
    template <typename T>
    DLLLOCAL T* getManagedUserData() const {
        return static_cast<T*>(getManagedUserData());
    }

    //! rechecks for inherited methods in base classes when adding builtin classes
    DLLEXPORT void recheckBuiltinMethodHierarchy();

    //! returns the user variant for the given non-static method and argument types
    /** argTypeList must have a non-null value for each type in the list
    */
    DLLEXPORT const QoreExternalMethodVariant* findUserMethodVariant(const char* name, const QoreMethod*& method, const type_vec_t& argTypeList) const;

    //! adds a class constant to the class
    /** @param name the name of the constant; cannot be the same as the name of a static variable
        @param value the value of the constant
        @param access the access protection of the constant
        @param typeInfo only need to set if the value assigned to the constant is not an internally-defined type and therefore the type info cannot be automatically determined, otherwise this parameter may be passed as NULL, in which case the type info will be automatically determined
    */
    DLLEXPORT void addBuiltinConstant(const char* name, QoreValue value, ClassAccess access = Public, const QoreTypeInfo* typeInfo = nullptr);

    //! adds a static variable to the class
    /** @param name the name of the static variable; cannot be the same as the name of a class constant
        @param value the initial of the static variable
        @param access the access protection of the static variable
        @param typeInfo only need to set if the initial value assigned to the static variable (as given by the 'value' parameter) is not an internally-defined type and therefore the type info cannot be automatically determined, otherwise this parameter may be passed as NULL, in which case the type info will be automatically determined
    */
    DLLEXPORT void addBuiltinStaticVar(const char* name, QoreValue value, ClassAccess access = Public, const QoreTypeInfo* typeInfo = nullptr);

    //! Adds a static variable whose value is read from and written to external storage
    /** Use this instead of addBuiltinStaticVar() when the variable mirrors a value owned by the module (such as a
        field of a foreign runtime) that can change independently of %Qore code; a variable holding a copy of such a
        value silently diverges from it.  Every read calls \a get, and every assignment calls \a set once the
        assignment is complete; the \c remove and \c delete operators read the value with \a get and call \a set
        with no value.

        @param name the name of the variable
        @param access the access permission for the variable
        @param typeInfo the type of the variable; a value returned by \a get that the type rejects raises an
        exception in the reading code, as an assignment of such a value would
        @param get called to read the variable's value; must return a new reference
        @param set called with a new reference to the value assigned; takes ownership of the value
        @param ptr module data passed to \a get and \a set
        @param del called with \a ptr when the variable is deleted, to release the module data

        @note %Qore serializes neither the accessors nor a read-modify-write of the variable (such as
        <tt>Class::var++</tt>), since the value is not held by the variable; the module must make its own storage
        safe for concurrent access

        @since %Qore 3.0
    */
    DLLEXPORT void addBuiltinStaticVarWithAccessors(const char* name, ClassAccess access,
            const QoreTypeInfo* typeInfo, q_static_var_get_t get, q_static_var_set_t set, const void* ptr = nullptr,
            q_static_var_del_t del = nullptr);

    //! rescan builtin parent classes in a class hierarchy; to be used with out-of-order class hierarchy construction
    /** For example, when Qore classes are generated externally such as with the jni module, parent class
        information may need to be rescanned after adding to the class hierarchy to ensure that all
        virtual parents are correctly marked in child classes

        @since %Qore 0.8.13
    */
    DLLEXPORT void rescanParents();

    //! sets the class's public member flag so that undeclared member references will fail
    /** @since %Qore 0.8.13
    */
    DLLEXPORT void setPublicMemberFlag();

    //! sets the class's gate access flag so that memberGate() and methodGate() methods will be called with an extra boolean argument giving the current class access before the call
    /** @since %Qore 0.8.13
    */
    DLLEXPORT void setGateAccessFlag();

    //! Sets the language for classes imported from another programming language
    /** @since %Qore 1.0.1
     */
    DLLEXPORT void setLanguage(const char* lang);

    //! Returns the language this class is written in
    /** @return \c Qore for Qore classe, \c Java for Java classes, and \c Python for Python classes

        @since %Qore 1.0.1
     */
    DLLEXPORT const char* getLanguage() const;

    //! Sets relaxed abstract matching
    /** For use with languages that do not support exact type mappings from Qore

        @since %Qore 1.0.1
     */
    DLLEXPORT void setRelaxedAbstractMatch();

    //! Returns the relaxed abstract matching flag
    /** For use with languages that do not support exact type mappings from Qore

        @return the relaxed abstract matching flag

        @since %Qore 1.0.1
     */
    DLLEXPORT bool getRelaxedAbstractMatch() const;

    //! Resolves abstract method variants against parent class implementations at runtime
    /** For use with classes created dynamically at runtime (e.g., JNI classes imported through Python)
        where abstract method resolution needs to happen after class creation.

        This method checks all abstract method variants against parent class implementations
        and removes abstract variants that have matching concrete implementations in parent classes.

        The class is resolved by the first call, and again by the first call after its abstract resolution input
        changed: a normal method or a variant of one was added to it or to one of its ancestors (addMethod(),
        addAbstractMethod() and the like), a base class was added to it or to one of its ancestors,
        setRelaxedAbstractMatch() was called, or the resolution of an ancestor resolved a variant or created a method;
        any other call returns without a write (after reading the state of the class and of its ancestors), so it can
        be made for a copy of the class (QoreClass(const QoreClass&), which shares the data of the class) by any
        thread, also while other threads use the class.  Calls that resolve are serialized by a lock of
        the library: threads that resolve copies of the same class at the same time do not write its data at once.
        The lock is taken after any lock that the caller holds (such as the parse lock of a Program); it must not be
        called from code that runs under it (no callback of the library is made under it).

        @note Before the class is published (registered in a namespace), a resolution writes the data of the class
        (the inheritance lists of its methods, its method map and its abstract methods).  Once it is published, a
        resolution changes only its abstract methods, and only while the class is not complete (a parent class of it
        still gets base classes or methods): they are replaced as a whole under the lock, which their readers take
        until the class is complete; its methods, which other threads look up and call without a lock, are not
        changed (qore#7702).  An abstract method that only a method created in the class would implement stays
        abstract then, and so does one that a method added to an ancestor after the class was complete would
        implement.  A class resolved before it or its ancestors changed is resolved again when it is registered.

        @since %Qore 3.0
     */
    DLLEXPORT void runtimeResolveAbstractMethods();

    //! Finds the given local member or returns nullptr
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreExternalNormalMember* findLocalMember(const char* name) const;

    //! Finds the given local static member or returns nullptr
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreExternalStaticMember* findLocalStaticMember(const char* name) const;

    //! returns the full namespace path of the class
    /** @param anchored if true then the path will always be prefixed by "::" for the unnamed root namespace

        @since %Qore 0.9
    */
    DLLEXPORT std::string getNamespacePath(bool anchored = false) const;

    //! Returns the root-justified namespace path of the class including the class name
    /** @note equivalent to getNamespacePath(true)

        @since %Qore 1.0
    */
    DLLEXPORT const char* getPath() const;

    //! returns true if the classes are equal
    /** @since %Qore 0.9
    */
    DLLEXPORT bool isEqual(const QoreClass& cls) const;

    //! returns a binary hash for the class's API
    /** @since %Qore 0.9
    */
    DLLEXPORT BinaryNode* getBinaryHash() const;

    //! Throws a Qore-language exception if the class cannot be instantiated
    /** @since %Qore 0.9
    */
    DLLEXPORT int runtimeCheckInstantiateClass(ExceptionSink* xsink) const;

    //! Throws a Qore-language exception if a Program's sandboxing restrictions do not allow the class
    /** The class's functional domain is checked as when a class is named in source code: the Program must not
        exclude a domain that it can restrict (for example \c FILESYSTEM, excluded by \c PO_NO_FILESYSTEM), and it
        must allow a domain that it has to allow explicitly (for example \c DEBUGGER, allowed by
        \c PO_ALLOW_DEBUGGER).

        Code that instantiates a class it resolves at runtime, for example by name or through reflection, must make
        this check, because the class was not checked when the code was parsed.

        @param pgm the Program whose sandboxing restrictions apply
        @param xsink raises \c CREATE-OBJECT-ERROR if the Program's sandboxing restrictions do not allow the class

        @return 0 if the Program allows the class, -1 if an exception was raised

        @note this method checks only the Program's sandboxing restrictions; runtimeCheckInstantiateClass() checks
        whether the class can be instantiated at all

        @since %Qore 3.0
    */
    DLLEXPORT int runtimeCheckDomain(const QoreProgram& pgm, ExceptionSink* xsink) const;

    //! Finds the given constant or returns nullptr if not found
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreExternalConstant* findConstant(const char* name) const;

    //! Returns the namespace that owns this class
    /** @return the owning namespace, or @c nullptr if there is none; see @ref getProgram() for when
        that happens

        @note the namespace is destroyed with the %Program that owns it (getProgram()), possibly in another thread,
        while the class, or a copy of it in another %Program, is still in use: the caller uses the namespace returned
        only while it keeps that %Program from being destroyed, for example from code running in it

        @since %Qore 0.9
    */
    DLLEXPORT const QoreNamespace* getNamespace() const;

    //! Returns true if the class passed as an argument is present in the current class's hierachy, even if not accessible from the class due to private:internal inheritance
    /** @since %Qore 0.9
    */
    DLLEXPORT bool inHierarchy(const QoreClass& cls, ClassAccess& n_access) const;

    //! Returns true if the class passed as an argument is present in the current class's hierachy, even if not accessible from the class due to private:internal inheritance; does not check injected compatibility
    /** @since %Qore 1.0.3
    */
    DLLEXPORT bool inHierarchyStrict(const QoreClass& cls, ClassAccess& n_access) const;

    //! Returns true if the class has at least one locally-declared transient member
    /** @since %Qore 0.9
    */
    DLLEXPORT bool hasTransientMember() const;

    //! Returns the module name the class was loaded from or nullptr if it is a builtin class
    /** @since %Qore 0.9
    */
    DLLEXPORT const char* getModuleName() const;

    //! Sets a key value in the class's key-value store unconditionally
    /** @param key the key to store
        @param val the value to store; must be already referenced for storage

        @return any value previously stored in that key; must be dereferenced by the caller

        @note All class key-value operations are atomic

        @since %Qore 1.0
    */
    DLLEXPORT QoreValue setKeyValue(const std::string& key, QoreValue val);

    //! Sets a key value in the class's key-value store only if no value exists for the given key
    /** @param key the key to store
        @param val the value to store; must be already referenced for storage

        @return returns \a value if another value already exists for that key, otherwise returns no value

        @note
        - All class key-value operations are atomic
        - if \a value is returned, the caller must dereference it

        @since %Qore 1.0
    */
    DLLEXPORT QoreValue setKeyValueIfNotSet(const std::string& key, QoreValue val);

    //! Sets a key value in the class's key-value store only if no value exists for the given key
    /** @param key the key to store
        @param str the string to store; will be converted to a QoreStringNode if stored

        @return true if the value was set, false if not (a value is already in place)

        @note All class key-value operations are atomic

        @since %Qore 1.0
    */
    DLLEXPORT bool setKeyValueIfNotSet(const std::string& key, const char* str);

    //! Returns a referenced key value from the class's key-value store
    /** @param key the key to check

        @return the value corresponding to the key; the caller is responsible for dereferencing the value returned

        @note All class key-value operations are atomic

        @since %Qore 1.0
    */
    DLLEXPORT QoreValue getReferencedKeyValue(const std::string& key) const;

    //! Returns a referenced key value from the class's key-value store
    /** @param key the key to check

        @return the value corresponding to the key; the caller is responsible for dereferencing the value returned

        @note All class key-value operations are atomic

        @since %Qore 1.0.13
    */
    DLLEXPORT QoreValue getReferencedKeyValue(const char* key) const;

    //! returns true if the class has one or more parent classes
    DLLEXPORT bool hasParentClass() const;

    //! returns true if the class has any publicly-declared members
    DLLEXPORT bool hasPublicMembersInHierarchy() const;

    //! Returns an expression that can be used to create a new object when executed
    /** @param args the arguments to the call; may be nullptr; the call takes over ownership of the reference
    */
    DLLEXPORT AbstractQoreNode* getNewObjectExpression(QoreListNode* args = nullptr) const;

protected:
    //! Deletes the object and frees all memory
    DLLEXPORT virtual ~QoreClass();

    //! For use with QoreClass::copyImport()
    DLLEXPORT QoreClass();

private:
    QoreClass& operator=(const QoreClass&) = delete;

    //! private implementation of the class
    class qore_class_private* priv;
};

//! To be used to iterate through a class's normal (non-static) methods
class QoreMethodIterator {
private:
    void* priv;

public:
    DLLEXPORT QoreMethodIterator(const QoreClass& qc);
    DLLEXPORT ~QoreMethodIterator();
    DLLEXPORT bool next();
    DLLEXPORT const QoreMethod* getMethod() const;
};

//! To be used to iterate through a class's static methods
class QoreStaticMethodIterator {
private:
    void* priv;

public:
    DLLEXPORT QoreStaticMethodIterator(const QoreClass& qc);
    DLLEXPORT ~QoreStaticMethodIterator();
    DLLEXPORT bool next();
    DLLEXPORT const QoreMethod* getMethod() const;
};

//! allows for temporary storage of a QoreClass pointer
/** @since %Qore 0.8.13
 */
class QoreClassHolder {
public:
    //! creates the object
    DLLLOCAL QoreClassHolder(QoreClass* c) : c(c) {
    }

    //! releases the reference to the QoreClass object if still managed
    /** The class is deleted with its last reference: a subclass references each of its ancestors, so a parent class
        released here while a subclass exists is kept until the subclass is destroyed
    */
    DLLEXPORT ~QoreClassHolder();

    //! implicit conversion to QoreClass*
    DLLLOCAL operator QoreClass*() const {
        return c;
    }

    //! releases the QoreClass*
    DLLLOCAL QoreClass* release() {
        auto rv = c;
        c = 0;
        return rv;
    }

private:
    //! the object being managed
    QoreClass* c;
};

//! creates a builtin class
/** Keep a newly created class in a QoreClassHolder until transferring ownership with
    QoreNamespace::addSystemClass(). A subclass references its ancestors, so releasing a parent class
    keeps it alive until its last reference is released.
*/
class QoreBuiltinClass : public QoreClass {
public:
    //! Creates the object and marks it as a builtin class
    /** Also marks the source program for the class, however the source program's reference count is not increased
        in this call, and in the destructor no dereference is made either.  The class holds a dependency reference
        on the Program (see QoreProgram::depRef()) that it releases when the class is destroyed: a class that is not
        added to a namespace of the Program is held only by its objects, which can outlive the Program, and a call of
        a method of the class after the Program has been deleted raises a \c PROGRAM-ERROR exception, as it does for
        a class that the Program declared (qore#7797).  QoreNamespace::addSystemClass() clears the source Program of
        the class and releases the dependency reference with it (qore#7890): a class in a namespace of the Program is
        released with the Program's namespace

        @since %Qore 1.0
    */
    DLLEXPORT QoreBuiltinClass(QoreProgram* pgm, const char* name, const char* path, int64 n_domain = QDOM_DEFAULT);

    //! creates the object and marks it as a builtin class
    DLLEXPORT QoreBuiltinClass(const char* name, const char* path, int64 n_domain = QDOM_DEFAULT);

    //! copies the object
    DLLEXPORT QoreBuiltinClass(const QoreBuiltinClass& old);

    //! Sets the module public flag (default true)
    DLLEXPORT void setModulePublic(bool v);

protected:
    //! Release the class through QoreClassHolder or its namespace
    /** @since %Qore 3.0 this destructor is protected */
    ~QoreBuiltinClass() override = default;

    //! for use with QoreClass::copyImport()
    DLLEXPORT QoreBuiltinClass();
};

//! iterates parent classes for a class with inheritance access information
/** @since %Qore 0.9
*/
class QoreParentClassIterator final {
public:
    //! creates the iterator; call next() to start iterating
    DLLEXPORT QoreParentClassIterator(const QoreClass& cls);

    //! destroys the object
    DLLEXPORT ~QoreParentClassIterator();

    //! returns advances to the next element (or to the first element if starting to iterate) and returns true if there is an element to query or returns false if at the end of the list
    DLLEXPORT bool next();

    //! returns true if the iterator is pointing at a valid element
    DLLEXPORT bool valid() const;

    //! returns the parent class
    DLLEXPORT const QoreClass& getParentClass() const;

    //! returns the type info for the parent class declaration
    /** This can differ from getParentClass().getTypeInfo() when the parent is declared as a parameterized class type.

        @since %Qore 3.0
    */
    DLLEXPORT const QoreTypeInfo* getTypeInfo() const;

    //! returns the access of the parent class
    DLLEXPORT ClassAccess getAccess() const;

private:
    std::unique_ptr<class qore_parent_class_iterator_private> priv;
};

//! iterates normal (non-static) members of a class
/** @since %Qore 0.9
*/
class QoreClassMemberIterator final {
public:
    //! creates the iterator; call next() to start iterating
    DLLEXPORT QoreClassMemberIterator(const QoreClass& cls);

    //! destroys the object
    DLLEXPORT ~QoreClassMemberIterator();

    //! returns advances to the next element (or to the first element if starting to iterate) and returns true if there is an element to query or returns false if at the end of the list
    DLLEXPORT bool next();

    //! returns true if the iterator is pointing at a valid element
    DLLEXPORT bool valid() const;

    //! returns the member
    DLLEXPORT const QoreExternalNormalMember& getMember() const;

    //! returns the member's name
    DLLEXPORT const char* getName() const;

private:
    std::unique_ptr<class qore_class_member_iterator_private> priv;
};

//! iterates static members of a class
/** @since %Qore 0.9
*/
class QoreClassStaticMemberIterator final {
public:
    //! creates the iterator; call next() to start iterating
    DLLEXPORT QoreClassStaticMemberIterator(const QoreClass& cls);

    //! destroys the object
    DLLEXPORT ~QoreClassStaticMemberIterator();

    //! returns advances to the next element (or to the first element if starting to iterate) and returns true if there is an element to query or returns false if at the end of the list
    DLLEXPORT bool next();

    //! returns true if the iterator is pointing at a valid element
    DLLEXPORT bool valid() const;

    //! returns the member
    DLLEXPORT const QoreExternalStaticMember& getMember() const;

    //! returns the member's name
    DLLEXPORT const char* getName() const;

private:
    std::unique_ptr<class qore_class_static_member_iterator_private> priv;
};

//! iterates class constants
/** @since %Qore 0.9
*/
class QoreClassConstantIterator final {
public:
    //! creates the iterator; call next() to start iterating
    DLLEXPORT QoreClassConstantIterator(const QoreClass& cls);

    //! destroys the object
    DLLEXPORT ~QoreClassConstantIterator();

    //! returns advances to the next element (or to the first element if starting to iterate) and returns true if there is an element to query or returns false if at the end of the list
    DLLEXPORT bool next();

    //! returns true if the iterator is pointing at a valid element
    DLLEXPORT bool valid() const;

    //! returns the
    DLLEXPORT const QoreExternalConstant& get() const;

private:
    std::unique_ptr<class qore_class_constant_iterator> priv;
};

//! iterates the class hierarchy in the order of constructor execution
/** @see QoreClassDestructorHierarchyIterator

    @since %Qore 0.9
*/
class QoreClassHierarchyIterator final {
public:
    //! creates the iterator; call next() to start iterating
    DLLEXPORT QoreClassHierarchyIterator(const QoreClass& cls);

    //! destroys the object
    DLLEXPORT ~QoreClassHierarchyIterator();

    //! returns advances to the next element (or to the first element if starting to iterate) and returns true if there is an element to query or returns false if at the end of the list
    DLLEXPORT bool next();

    //! returns true if the iterator is pointing at a valid element
    DLLEXPORT bool valid() const;

    //! returns the parent class
    DLLEXPORT const QoreClass& get() const;

    //! returns true if the class has virtual inheritance, meaning that it is a builtin class without its own private data
    /** if true, compatible private data is supplied by a child class
    */
    DLLEXPORT bool isVirtual() const;

private:
    std::unique_ptr<class qore_class_hierarchy_iterator> priv;
};

//! iterates the class hierarchy in the order of destructor execution
/** @see QoreClassHierarchyIterator

    @since %Qore 0.9
*/
class QoreClassDestructorHierarchyIterator {
public:
    //! creates the iterator; call next() to start iterating
    DLLEXPORT QoreClassDestructorHierarchyIterator(const QoreClass* cls);

    //! destroys the object
    DLLEXPORT ~QoreClassDestructorHierarchyIterator();

    //! returns advances to the next element (or to the first element if starting to iterate) and returns true if there is an element to query or returns false if at the end of the list
    DLLEXPORT bool next();

    //! returns true if the iterator is pointing at a valid element
    DLLEXPORT bool valid() const;

    //! returns the parent class
    DLLEXPORT const QoreClass* get() const;

    //! returns true if the class has virtual inheritance, meaning that it is a builtin class without its own private data
    /** if true, compatible private data is supplied by a child class
    */
    DLLEXPORT bool isVirtual() const;

private:
    class qore_class_destructor_hierarchy_iterator* priv;
};

DLLEXPORT const char* get_access_string(ClassAccess access);

//! Records a module as the owner of the classes that the current thread creates while the helper is in scope
/** A class records the module in whose context it is created as its owner (QoreClass::getModuleName()), which
    compiled (AOT) code uses to refer to it, and which decides whose class it is when a module refers to it.  A binary
    module that creates classes on demand for any %Program that uses them (ex: the jni module, which creates a class
    for each Java class that is used, shared by every %Program) would otherwise give each class the module of the code
    that happened to use it first in the process, which depends on the order in which modules are loaded; with this
    helper, the classes that it creates have the owner that it gives (ex: its own name).

    The helper is a C++ API for binary modules only (Qore code cannot set the owner of a class).  It nests: the owner
    of the innermost helper applies, and the previous one is restored when it goes out of scope, also when an
    exception unwinds it.  It changes only the owner recorded for what is created in its scope: classes, their methods
    and constants, and also the functions and the constants of namespaces that code of the same %Program and module
    context creates then (ex: code that a Java static initializer calls back in the same %Program, which parses code);
    a copy of a class keeps the owner of the class that it copies.

    The owner applies only in the context in which the helper is created: the module context (the module being loaded,
    if any) and the current %Program.  Code that runs in another context while the helper is in scope, such as a module
    loaded or a %Program parsed by code that the module calls (ex: the static initializer of a Java class), creates its
    classes, functions and constants with the module of its own context, as without the helper.

    The name must be the module's own name: it is recorded as the module of the definitions, which compiled modules
    refer to them by (\c @qore-module:<name>); a name that is empty or that contains a character that delimits those
    references (a newline, \c <, \c > or \c ,) is ignored (the owner that applied before the helper stays).

    The helper must be a local variable (it is made on the stack and destroyed in the reverse order of its creation, as
    it restores the owner that applied before it); it cannot be allocated with \c new.  It can be made on a thread that
    %Qore does not know (a thread of a library), where it changes the owner of nothing that such a thread creates.

    @par Example:
    @code{.cpp}
// the classes created on demand for the Java classes are owned by this module, whatever code uses them first
QoreClassOwnerModuleHelper owner("jni");
QoreClass* qc = createQoreClassForJavaClass(...);
    @endcode

    @see _QORE_HAS_CLASS_OWNER_MODULE_HELPER

    @since %Qore 3.0
*/
class QoreClassOwnerModuleHelper {
public:
    //! Sets the owner of the classes that the current thread creates while the helper is in scope
    /** @param module_name the name of the module that owns the classes (the module's own name); must remain valid
        while the helper is in scope; nullptr for the module in whose context a class is created (the default); a
        name that is empty or that contains a newline, \c <, \c > or \c , is ignored
    */
    DLLEXPORT QoreClassOwnerModuleHelper(const char* module_name) noexcept;

    //! The helper is made on the stack only
    void* operator new(size_t) = delete;
    void* operator new[](size_t) = delete;

    //! Restores the owner that applied before the helper
    DLLEXPORT ~QoreClassOwnerModuleHelper() noexcept;

    QoreClassOwnerModuleHelper(const QoreClassOwnerModuleHelper&) = delete;
    QoreClassOwnerModuleHelper& operator=(const QoreClassOwnerModuleHelper&) = delete;

private:
    //! the owner that applied before the helper
    const char* prev;
    //! the module context of the owner that applied before the helper
    const char* prev_context;
    //! the %Program of the owner that applied before the helper
    const QoreProgram* prev_pgm;
};

#endif // _QORE_QORECLASS_H
