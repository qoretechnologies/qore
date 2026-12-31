/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QoreReflection.h external reflection API definitions */
/*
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

#ifndef _QORE_QOREREFLECTION_H

#define _QORE_QOREREFLECTION_H

#include <qore/QoreParseOptions.h>

class QoreExternalProgramLocation;
class QoreClass;
class TypedHashDecl;
class QoreEnumDecl;
class QoreNamespace;
class QoreProgram;
class QoreTypeInfo;
class QoreValue;
class QoreString;
class QoreStringNode;
class QoreHashNode;
class QoreListNode;
class ExceptionSink;

#include <qore/common.h>

//! external wrapper class for function and call variants
/** @since %Qore 0.9
*/
class QoreExternalVariant {
public:
    //! returns the class for a method variant or nullptr for a normal variant
    DLLEXPORT const QoreClass* getClass() const;

    //! returns the signature for the variant
    DLLEXPORT const char* getSignatureText() const;

    //! returns binary-or-combined code flags
    DLLEXPORT int64 getCodeFlags() const;

    //! returns true if the variant has the module public flag set
    DLLEXPORT bool isModulePublic() const;

    //! returns true if the variant has the synchronized flag set
    DLLEXPORT bool isSynchronized() const;

    //! returns true if the variant is builtin
    DLLEXPORT bool isBuiltin() const;

    //! returns true if the variant accepts named-argument calls
    DLLEXPORT bool isNamedCallable() const;

    //! returns true if the variant has a function body
    DLLEXPORT bool hasBody() const;

    //! returns the functional domain of the variant
    DLLEXPORT int64 getDomain() const;

    //! returns the number of parameters
    DLLEXPORT unsigned numParams() const;

    //! returns the return type
    DLLEXPORT const QoreTypeInfo* getReturnTypeInfo() const;

    //! returns the parameter types for the variant
    DLLEXPORT const type_vec_t& getParamTypeList() const;

    //! returns a list of default arguments for the variant
    DLLEXPORT const arg_vec_t& getDefaultArgList() const;

    //! returns a list of parameter names for the variant
    DLLEXPORT const name_vec_t& getParamNames() const;

    //! returns the source location of the variant
    DLLEXPORT const QoreExternalProgramLocation* getSourceLocation() const;

    //! returns the message of the deprecated("...") modifier of a deprecated user variant, or nullptr if none
    /** @since %Qore 3.0
    */
    DLLEXPORT const QoreStringNode* getDeprecationMessage() const;

private:
    //! not implemented
    DLLLOCAL QoreExternalVariant();
};

//! external wrapper class for method variants
/** @since %Qore 0.9
*/
class QoreExternalMethodVariant : public QoreExternalVariant {
public:
    //! returns the method for a method variant
    DLLEXPORT const QoreMethod* getMethod() const;

    //! returns true if the method variant is abstract
    DLLEXPORT bool isAbstract() const;

    //! returns true if the method variant is final
    DLLEXPORT bool isFinal() const;

    //! returns true if the method variant is static
    DLLEXPORT bool isStatic() const;

    //! returns true if the method variant is const-qualified
    DLLEXPORT bool isConstMethod() const;

    //! returns the access info for the member
    DLLEXPORT ClassAccess getAccess() const;

    //! returns a string for the access info for the member
    DLLEXPORT const char* getAccessString() const;

private:
    //! not implemented
    DLLLOCAL QoreExternalMethodVariant();
};

//! Keeps the declarations that a type refers to: the hashdecls, classes and enums in it and in its element types
/** The type info of a hashdecl or class type (and of a type derived from one, such as \c list<hash<H>>) is freed
    with the declaration, which the Program that declared it releases when it is deleted; a holder of the type that
    can outlive the values of that type, such as a reflection handle, keeps the declarations with this object.

    @since %Qore 3.0
*/
class QoreExternalTypeDeclRefs {
public:
    //! References the declarations that \a ti refers to
    DLLEXPORT QoreExternalTypeDeclRefs(const QoreTypeInfo* ti);

    //! Releases the references
    DLLEXPORT ~QoreExternalTypeDeclRefs();

    DLLLOCAL QoreExternalTypeDeclRefs(const QoreExternalTypeDeclRefs&) = delete;
    DLLLOCAL QoreExternalTypeDeclRefs& operator=(const QoreExternalTypeDeclRefs&) = delete;

private:
    class qore_type_decl_refs_private* priv = nullptr;
};

//! external wrapper base class for class and hashdecl members
/** @since %Qore 0.9
*/
class QoreExternalMemberBase {
public:
    //! returns the type info for the member
    DLLEXPORT const QoreTypeInfo* getTypeInfo() const;

    //! Returns the member type with the type arguments of the class used for lookup
    /** @param cls the class used for member lookup
        @param receiver the object's instantiated type, or nullptr for a lookup by class alone
        @since %Qore 3.0
    */
    DLLEXPORT const QoreTypeInfo* getTypeInfo(const QoreClass& cls, const QoreTypeInfo* receiver) const;


    //! evaluates the initialization expression for the member and returns the referenced value
    /** The expression is code of the Program that declared the member, which must not have been deleted; use the
        variant that takes the class or hashdecl of the member to have that checked

        The expression is evaluated without an object, in the context of the class that declares a normal member; a
        \c MEMBER-INITIALIZER-ERROR exception is raised for one that needs an object (see
        getDefaultValue(const QoreClass&, ExceptionSink*) const)
    */
    DLLEXPORT QoreValue getDefaultValue(ExceptionSink* xsink) const;

    //! evaluates the initialization expression for a member of the given class and returns the referenced value
    /** @param cls the class that declares the member
        @param xsink Qore-language exception info is stored here; \c PROGRAM-ERROR is raised if the Program that
        defined the class has been deleted, \c MEMBER-INITIALIZER-ERROR if the initialization expression of a normal
        member needs an object (it refers to \c self, to a member or a method of the object, or uses the
        \c background operator, also in a closure that it creates); such an expression is not evaluated

        The Program that defined the class is kept while the expression is evaluated; it is evaluated without an
        object, in the context of the class that declares the member, and outside of any closure of the caller

        @since %Qore 3.0
    */
    DLLEXPORT QoreValue getDefaultValue(const QoreClass& cls, ExceptionSink* xsink) const;

    //! As getDefaultValue(const QoreClass&, ExceptionSink*) const with the concrete type of the reflected object
    /** @param cls the class used for member lookup
        @param receiver the object's instantiated type, or nullptr for a lookup by class alone
        @param name the member name for conversion errors
        @param xsink receives evaluation and conversion exceptions
        @since %Qore 3.0
    */
    DLLEXPORT QoreValue getDefaultValue(const QoreClass& cls, const QoreTypeInfo* receiver, const char* name,
        ExceptionSink* xsink) const;

    //! evaluates the initialization expression for a member of the given hashdecl and returns the referenced value
    /** @param hd the hashdecl that declares the member
        @param xsink Qore-language exception info is stored here; \c PROGRAM-ERROR is raised if the Program that
        declared the hashdecl has been deleted

        The Program that declared the hashdecl is kept while the expression is evaluated

        @since %Qore 3.0
    */
    DLLEXPORT QoreValue getDefaultValue(const TypedHashDecl& hd, ExceptionSink* xsink) const;

    //! returns the source location of the member's declaration
    DLLEXPORT const QoreExternalProgramLocation* getSourceLocation() const;

private:
    //! not implemented
    DLLLOCAL QoreExternalMemberBase();
};

//! external wrapper base class for class members
/** @since %Qore 0.9
*/
class QoreExternalMemberVarBase : public QoreExternalMemberBase {
public:
    //! returns the access info for the member
    DLLEXPORT ClassAccess getAccess() const;

    //! returns a string for the access info for the member
    DLLEXPORT const char* getAccessString() const;

private:
    //! not implemented
    DLLLOCAL QoreExternalMemberVarBase();
};

//! external wrapper base class for class static members
/** @since %Qore 0.9
*/
class QoreExternalStaticMember : public QoreExternalMemberVarBase {
public:
    //! returns the current value of the member; caller owns an reference returned
    /** Returns no value if the calling Program cannot access the member: the Program that defines its class has
        been deleted (see setValue(), which raises \c PROGRAM-ERROR then)

        If this is the first access to the member and its initializer was left to it, the initializer is run; no value
        is returned if it raises an exception
    */
    DLLEXPORT QoreValue getValue() const;

    //! sets the value of the member
    /** @param val the value to set
        @param xsink Qore-language exception info is stored here

        @return 0 = no error, -1 Qore-language exception raised
    */
    DLLEXPORT int setValue(const QoreValue val, ExceptionSink* xsink) const;

    //! sets the value of the member for the code of a given Program
    /** The write is refused with \c MODULE-VARIABLE-READ-ONLY when the member belongs to a class of a trusted module
        and \a writer is another Program that may not change a module's state: one that is sandboxed or has
        \c PO_NO_PROCESS_CONTROL set (see @ref module_public_variables).  Code that writes for another Program, such
        as the reflection API, which runs in the Program that defines the class, passes the Program of the code that
        asks for the write.

        @param val the value to set
        @param writer the Program of the code that asks for the write
        @param xsink Qore-language exception info is stored here

        @return 0 = no error, -1 Qore-language exception raised

        @since %Qore 3.0
    */
    DLLEXPORT int setValue(const QoreValue val, const QoreProgram* writer, ExceptionSink* xsink) const;

private:
    //! not implemented
    DLLLOCAL QoreExternalStaticMember();
};

//! external wrapper base class for class normal members
/** @since %Qore 0.9
*/
class QoreExternalNormalMember : public QoreExternalMemberVarBase {
public:
    //! returns true if the member is transient (i.e. will not be serialized)
    DLLEXPORT bool isTransient() const;

private:
    //! not implemented
    DLLLOCAL QoreExternalNormalMember();
};

//! external wrapper class for source code location information
/** @since %Qore 0.9
*/
class QoreExternalProgramLocation {
public:
   //! returns a hash of the given source location
    DLLEXPORT QoreHashNode* getHash() const;

private:
    //! not implemented
    DLLLOCAL QoreExternalProgramLocation();
};

//! external wrapper class for constants
/** @since %Qore 0.9
*/
class QoreExternalConstant {
public:
    //! returns the constant name
    DLLEXPORT const char* getName() const;

    //! returns the module name, if any, otherwise returns nullptr
    /** @since %Qore 0.9.5
    */
    DLLEXPORT const char* getModuleName() const;

    //! returns true if the constant has the module public flag set
    DLLEXPORT bool isModulePublic() const;

    //! returns true if the constant is builtin
    DLLEXPORT bool isBuiltin() const;

    //! returns the type info for the constant
    DLLEXPORT const QoreTypeInfo* getTypeInfo() const;

    //! Returns the functional domain required to read the value
    DLLEXPORT int64 getDomain() const;

    //! returns the value of the constant; caller owns any reference returned
    DLLEXPORT QoreValue getReferencedValue() const;

    //! returns the value of the constant
    DLLEXPORT const QoreValue getValue() const;

    //! returns the source code location of the constant's definition
    DLLEXPORT const QoreExternalProgramLocation* getSourceLocation() const;

    //! returns the access info for the constant
    DLLEXPORT ClassAccess getAccess() const;

private:
    //! not implemented
    DLLLOCAL QoreExternalConstant();
};

class QoreExternalFunction {
public:
    //! returns the function name
    DLLEXPORT const char* getName() const;

    //! returns the module name, if any, otherwise returns nullptr
    /** @since %Qore 0.9.5
    */
    DLLEXPORT const char* getModuleName() const;

    //! returns the class for the function if the function belongs to a class method or nullptr if not
    DLLEXPORT const QoreClass* getClass() const;

    //! returns true if the function has a variant with the module public flag set
    /** @since %Qore 3.0
    */
    DLLEXPORT bool isModulePublic() const;

    //! returns a variant matching the arguments exactly or throws a Qore-language exception and returns nullptr
    DLLEXPORT const QoreExternalVariant* findVariant(const type_vec_t& type_vec, ExceptionSink* xsink) const;

    //! returns a variant matching the arguments among the variants that a caller may see
    /** As findVariant(const type_vec_t&, ExceptionSink*), but a user variant that a user module does not export
        is not considered when the export boundary of \a pgm applies to \a caller (see
        QoreReflectionCaller::canSeeVariant()).

        @param type_vec the parameter types
        @param pgm the Program where the function is defined
        @param caller the code looking up the variant
        @param xsink raises an exception if no visible variant matches

        @note Do not use this function with class methods

        @since %Qore 3.0
    */
    DLLEXPORT const QoreExternalVariant* findVariant(const type_vec_t& type_vec, const QoreProgram* pgm,
            const class QoreReflectionCaller& caller, ExceptionSink* xsink) const;

    //! returns true if the function is builtin
    DLLEXPORT bool isBuiltin() const;

    //! returns true if the function has been injected as a dependency injection
    DLLEXPORT bool isInjected() const;

    //! returns the number of variants for this function
    DLLEXPORT unsigned numVariants() const;

    //! evaluates the function with the given variant (which must belong to the function) and program (where the function must be defined) and returns the result
    /** The functional domains of the variant, also of a fixed \a variant, are checked as when the call selects the
        variant: against the options of the Program that the call runs in (the Program that defines a user variant,
        otherwise \a pgm), and the domains declared on a user variant against those of the code making the call, which
        is \a pgm if the call enters it first (a function that another Program defines, called in a \a pgm that is not
        the current Program), otherwise the calling code.  The check of a builtin variant of an uncontrolled API
        includes the restriction classes that its runtime does not enforce (qore#7832), as that of a call does.

        @note Do not use this function with class methods
    */
    DLLEXPORT QoreValue evalFunction(const QoreExternalVariant* variant, const QoreListNode* args, QoreProgram* pgm,
            ExceptionSink* xsink) const;

    //! evaluates the function on behalf of a caller captured at a reflection entry point
    /** The functional domain of the variant called - the given one, or the one selected for the arguments - must be
        allowed both by the caller and by \a pgm (see QoreReflectionCaller); the function body then runs in \a pgm
        with its own parse options, as in a call from code in \a pgm.

        @param variant the variant to call, or nullptr to select it for the arguments
        @param args the arguments
        @param pgm the Program where the function is defined
        @param caller the code calling the function
        @param xsink raises \c INVALID-FUNCTION-ACCESS if the caller or \a pgm does not allow the variant's
        functional domain, or \c REFLECTION-ACCESS-ERROR if the caller may not execute code in \a pgm

        @note Do not use this function with class methods

        @since %Qore 3.0
    */
    DLLEXPORT QoreValue evalFunction(const QoreExternalVariant* variant, const QoreListNode* args, QoreProgram* pgm,
            const class QoreReflectionCaller& caller, ExceptionSink* xsink) const;

    //! evaluates the function found in a namespace on behalf of a caller captured at a reflection entry point
    /** As evalFunction(const QoreExternalVariant*, const QoreListNode*, QoreProgram*, const QoreReflectionCaller&,
        ExceptionSink*), and when the export boundary of \a pgm applies to \a caller, the namespace that holds the
        function must be visible (QoreReflectionCaller::canSeeNamespace()), as for an importer of the module, which
        does not see a \c public function in a namespace that the module does not export.  Also when the export
        boundary applies, \a variant must be visible (QoreReflectionCaller::canSeeVariant()), and a variant selected
        for the arguments is selected among the visible variants only.

        @param variant the variant to call, or nullptr to select it for the arguments
        @param args the arguments
        @param pgm the Program where the function is defined
        @param ns the namespace that holds the function, or nullptr if it is not known
        @param caller the code calling the function
        @param xsink raises \c INVALID-FUNCTION-ACCESS if the caller or \a pgm does not allow the variant's
        functional domain, or \c REFLECTION-ACCESS-ERROR if the caller may not execute code in \a pgm or the function
        or variant is not exported to it

        @note Do not use this function with class methods

        @since %Qore 3.0
    */
    DLLEXPORT QoreValue evalFunction(const QoreExternalVariant* variant, const QoreListNode* args, QoreProgram* pgm,
            const QoreNamespace* ns, const class QoreReflectionCaller& caller, ExceptionSink* xsink) const;

    //! returns the first declared variant in the variant list
    DLLEXPORT const QoreExternalVariant* getFirstVariant() const;

    //! returns capabilities common to all variants
    /** Check variants for specific capabilities

        @since %Qore 0.9.5
    */
    DLLEXPORT int64 getDomain() const;

    //! returns flags common to all variants
    /** Check variants for specific flags

        @since %Qore 0.9.5
    */
    DLLEXPORT int64 getCodeFlags() const;

    //! returns flags common to the variants that a caller may see
    /** As getCodeFlags(), but a user variant that a user module does not export is excluded when the export
        boundary of \a pgm applies to \a caller (see QoreReflectionCaller::canSeeVariant()).

        @param pgm the Program where the function is defined
        @param caller the code inspecting the function

        @since %Qore 3.0
    */
    DLLEXPORT int64 getCodeFlags(const QoreProgram* pgm, const class QoreReflectionCaller& caller) const;

private:
    //! not implemented
    DLLLOCAL QoreExternalFunction();
};

class QoreExternalFunctionIterator {
public:
    DLLEXPORT QoreExternalFunctionIterator(const QoreExternalFunction& f);

    DLLEXPORT ~QoreExternalFunctionIterator();

    DLLEXPORT bool next();

    DLLEXPORT const QoreExternalVariant* getVariant();

private:
    class qore_external_function_iterator_private* priv;
};

class QoreExternalMethodFunction : public QoreExternalFunction {
public:
    //! returns the method for the function if the function belongs to a class method or nullptr if not
    DLLEXPORT const QoreMethod* getMethod() const;

    //! evaluates the function with the given variant (which must belong to the method) and program (where the method must be defined) and returns the result
    /** The call is decided as a direct call of the method from the calling code: if the class of the method has a
        Program of its own (its source Program, or the Program of the namespace that a builtin class without one was
        added to) and the calling code runs in another Program than \a pgm, \a pgm is not entered, the method call
        enters the Program of the class, and the functional domains of the variant are checked against the options of
        that Program and, for a builtin method, against those of the calling code; otherwise \a pgm is entered and
        the domains are checked against the options of the calling code.  A fixed \a variant is checked in the same
        way (see QoreObject::evalMethodVariant()).

        @param obj the object to call the method on
        @param variant the variant to call, or nullptr to select it for the arguments
        @param args the arguments
        @param pgm the Program where the method is defined
        @param xsink raises \c INVALID-FUNCTION-ACCESS if the call is not allowed
    */
    DLLEXPORT QoreValue evalNormalMethod(QoreObject* obj, const QoreExternalMethodVariant* variant,
            const QoreListNode* args, QoreProgram* pgm, ExceptionSink* xsink) const;

    //! evaluates the method as a static method with the given variant (which must belong to the method) and program (where the method must be defined) and returns the result
    /** The call is decided as by evalNormalMethod().

        @param variant the variant to call, or nullptr to select it for the arguments
        @param args the arguments
        @param pgm the Program where the method is defined
        @param xsink raises \c INVALID-FUNCTION-ACCESS if the call is not allowed
    */
    DLLEXPORT QoreValue evalStaticMethod(const QoreExternalMethodVariant* variant, const QoreListNode* args,
            QoreProgram* pgm, ExceptionSink* xsink) const;

    //! returns true if the method is static
    DLLEXPORT bool isStatic() const;

private:
    //! not implemented
    DLLLOCAL QoreExternalMethodFunction();
};

class QoreExternalGlobalVar {
public:
    //! returns the global variable's name
    DLLEXPORT const char* getName() const;

    //! returns true if the global variable has the module public flag set
    DLLEXPORT bool isModulePublic() const;

    //! returns true if the global variable is builtin
    DLLEXPORT bool isBuiltin() const;

    //! returns the type info for the global variable
    DLLEXPORT const QoreTypeInfo* getTypeInfo() const;

    //! returns the value of the global variable; caller owns any reference returned
    DLLEXPORT QoreValue getReferencedValue() const;

    //! returns the source code location of the global variable's definition
    DLLEXPORT const QoreExternalProgramLocation* getSourceLocation() const;

    //! sets the value of the global variable
    /** @param the value to set
        @param xsink Qore-language exception info is stored here

        @return 0 = no error, -1 Qore-language exception raised
    */
    DLLEXPORT int setValue(const QoreValue val, ExceptionSink* xsink) const;

    //! sets the value of the global variable for the code of a given Program
    /** The write is refused with \c MODULE-VARIABLE-READ-ONLY when the variable is a trusted module's (a variable of
        the module's Program, or an import of a module's public variable) and \a writer is another Program that may
        not change a module's state: one that is sandboxed or has \c PO_NO_PROCESS_CONTROL set (see
        @ref module_public_variables).  Code that writes for another Program, such as the reflection API, which runs
        in the Program that holds the variable, passes the Program of the code that asks for the write.

        @param val the value to set
        @param writer the Program of the code that asks for the write
        @param owner the Program that holds the variable
        @param xsink Qore-language exception info is stored here

        @return 0 = no error, -1 Qore-language exception raised

        @since %Qore 3.0
    */
    DLLEXPORT int setValue(const QoreValue val, const QoreProgram* writer, const QoreProgram* owner,
            ExceptionSink* xsink) const;

private:
    //! not implemented
    DLLLOCAL QoreExternalGlobalVar();
};

//! returns the name of the type; the argument may be nullptr meaning no type restrictions
DLLEXPORT const char* qore_type_get_name(const QoreTypeInfo* ti);

//! returns the full namespace path of the type; the argument may be nullptr meaning no type restrictions
/** @since %Qore 1.0
*/
DLLEXPORT const char* qore_type_get_path(const QoreTypeInfo* ti);

//! returns true if the types are equal; either argument may be nullptr meaning no type restrictions
DLLEXPORT bool qore_type_equal(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2);

//! returns true if ti2's return type is compatible with ti1's; either argument may be nullptr meaning no type restrictions
DLLEXPORT bool qore_type_is_output_compatible(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2);

//! returns true if ti2's return type is compatible with ti1 input (i.e. ti1 is assignable from ti2)
/** @param ti1 the type to check assignability to
    @param ti2 the type to see if it can be assigned to \a ti1

    @returns true if ti2's return type is compatible with ti1 input (i.e. ti1 is assignable from ti2)

    either argument may be nullptr meaning no type restrictions

    @since %Qore 0.9.4
*/
DLLEXPORT bool qore_type_is_assignable_from(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2);

//! returns true if ti2's return type is compatible with ti1 input (i.e. ti1 is assignable from ti2)
/** @param ti1 the type to check assignability to
    @param ti2 the type to see if it can be assigned to \a ti1
    @param may_not_match an output variable, if true then the assignment is not guaranteed to succeed and may fail at
    runtime

    @returns true if ti2's return type is compatible with ti1 input (i.e. ti1 is assignable from ti2)

    either argument may be nullptr meaning no type restrictions

    @since %Qore 0.9.4
*/
DLLEXPORT bool qore_type_is_assignable_from(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2, bool& may_not_match);

//! returns true if the given type can be assigned from the given value
/** @param t the type to check assignability to
    @param value the value to check if it can be assigned to \a t

    @returns a type match code for the assignability

    The type argument \a t may be nullptr meaning no type restrictions

    @since %Qore 0.9.4
*/
DLLEXPORT int qore_type_is_assignable_from(const QoreTypeInfo* t, QoreValue value);

//! processes the given value by the given type and returns the result; a Qore-language exception is thrown if the value is not assignable to the type
/**
    @since %Qore 0.9.4
*/
DLLEXPORT QoreValue qore_type_assign_value(const QoreTypeInfo* t, const QoreValue value, ExceptionSink* xsink);

//! returns the base type code for the type or NT_ALL for those that don't have types
/**
    @since %Qore 0.9.4
*/
DLLEXPORT qore_type_t qore_type_get_base_type(const QoreTypeInfo* t);

//! returns a hash of base types accepted by the type
/** @note equivalent to qore_type_get_accept_types(t, false)

    @since %Qore 0.9.4
*/
DLLEXPORT QoreHashNode* qore_type_get_accept_types(const QoreTypeInfo* t);

//! returns a hash of base types accepted by the type
/** @param t the type info to query
    @param simple if true then only simple types are returned by this call

    @since %Qore 2.0
*/
DLLEXPORT QoreHashNode* qore_type_get_accept_types(const QoreTypeInfo* t, bool simple);

//! returns a hash of base types returned by the type
/** @note equivalent to qore_type_get_return_types(t, false)

    @since %Qore 0.9.4
*/
DLLEXPORT QoreHashNode* qore_type_get_return_types(const QoreTypeInfo* t);

//! returns a hash of base types returned by the type
/** @param t the type info to query
    @param simple if true then only simple types are returned by this call

    @since %Qore 2.0
*/
DLLEXPORT QoreHashNode* qore_type_get_return_types(const QoreTypeInfo* t, bool simple);

//! returns true if the type's value can be converted to a scalar; the argument may be nullptr meaning no type restrictions
DLLEXPORT bool qore_type_can_convert_to_scalar(const QoreTypeInfo* ti);

//! returns true if the type has a default value; the argument may be nullptr meaning no type restrictions
DLLEXPORT bool qore_type_has_default_value(const QoreTypeInfo* ti);

//! returns the default value of the type (if any); the caller owns any reference returned; the argument may be nullptr meaning no type restrictions
DLLEXPORT QoreValue qore_type_get_default_value(const QoreTypeInfo* ti);

//! returns true if the types are compatible with inputs and outputs
DLLEXPORT bool qore_type_is_input_output_compatible(const QoreTypeInfo* ti1, const QoreTypeInfo* ti2);

//! returns true if the type is a typed code type (code<ReturnType(ParamTypes...)>)
/** @since %Qore 3.0
*/
DLLEXPORT bool qore_type_is_typed_code(const QoreTypeInfo* ti);

//! returns the return type of a typed code type, or nullptr if not a typed code type
/** @since %Qore 3.0
*/
DLLEXPORT const QoreTypeInfo* qore_type_get_code_return_type(const QoreTypeInfo* ti);

//! copies the parameter types of a typed code type to \a params; returns false if the type is not a typed code type
/** @since %Qore 3.0; the macro _QORE_HAS_CODE_PARAM_TYPES_BY_REF is defined for this form (issue #6936)
*/
DLLEXPORT bool qore_type_get_code_param_types(const QoreTypeInfo* ti, type_vec_t& params);

//! defined for qore_type_get_code_param_types(const QoreTypeInfo*, type_vec_t&) (issue #6936)
/** The earlier module API 2.3 headers declared only the deprecated
    qore_type_get_code_param_types(const QoreTypeInfo*), which the library still exports

    @since %Qore 3.0
*/
#define _QORE_HAS_CODE_PARAM_TYPES_BY_REF 1

//! returns a pointer to the parameter types of a typed code type, or nullptr if not a typed code type
/** @param ti the type

    @return a pointer to a vector of the parameter types that lives as long as the type, or nullptr if the type is not a
    typed code type; do not delete or modify it

    @note when a declaration that a parameter type is the type of is freed (a class, hashdecl or enum of a deleted
    Program), the library repoints the element to the declaration's tombstone first, as it does in the type itself;
    a caller that reads an element while that happens in another thread reads either pointer

    @deprecated use qore_type_get_code_param_types(const QoreTypeInfo*, type_vec_t&) instead, which copies the types;
    kept for the binary compatibility of modules built with the earlier module API 2.3 headers (issue #6936)

    @since %Qore 3.0
*/
DLLEXPORT const type_vec_t* qore_type_get_code_param_types(const QoreTypeInfo* ti);

//! returns true if a typed code type accepts variable arguments
/** @since %Qore 3.0
*/
DLLEXPORT bool qore_type_code_has_varargs(const QoreTypeInfo* ti);

//! returns true if the type is a parameterized class or hashdecl type
/** @since %Qore 3.0
 */
DLLEXPORT bool qore_type_is_parameterized(const QoreTypeInfo* ti);

//! copies the type arguments of a parameterized class or hashdecl type to \a args; returns false if the type is not
//! parameterized
/** @since %Qore 3.0; the macro _QORE_HAS_TYPE_ARGUMENTS_BY_REF is defined for this form (issue #6936)
 */
DLLEXPORT bool qore_type_get_type_arguments(const QoreTypeInfo* ti, type_vec_t& args);

//! defined for qore_type_get_type_arguments(const QoreTypeInfo*, type_vec_t&) (issue #6936)
/** The earlier module API 2.3 headers declared only the deprecated qore_type_get_type_arguments(const QoreTypeInfo*),
    which the library still exports

    @since %Qore 3.0
*/
#define _QORE_HAS_TYPE_ARGUMENTS_BY_REF 1

//! returns a pointer to the type arguments of a parameterized class or hashdecl type, or nullptr if not parameterized
/** @param ti the type

    @return a pointer to a vector of the type arguments, or nullptr if the type is not parameterized; do not delete or
    modify it.  For a parameterized class type, the vector lives as long as the type; when a declaration that a type
    argument is the type of is freed (a class, hashdecl or enum of a deleted Program), the library repoints the element
    to the declaration's tombstone first, as it does in the type itself, and a caller that reads an element while that
    happens in another thread reads either pointer.  For a parameterized hashdecl type, it is the vector of the
    concrete hashdecl, which lives as long as the hashdecl.

    @deprecated use qore_type_get_type_arguments(const QoreTypeInfo*, type_vec_t&) instead, which copies the types;
    kept for the binary compatibility of modules built with the earlier module API 2.3 headers (issue #6936)

    @since %Qore 3.0
 */
DLLEXPORT const type_vec_t* qore_type_get_type_arguments(const QoreTypeInfo* ti);

//! returns true if the type is a symbolic type parameter
/** @since %Qore 3.0
 */
DLLEXPORT bool qore_type_is_type_parameter(const QoreTypeInfo* ti);

//! returns the owner class for a symbolic class type parameter, or nullptr if the type is not a class type parameter
/** @since %Qore 3.0
 */
DLLEXPORT const QoreClass* qore_type_get_type_parameter_owner_class(const QoreTypeInfo* ti);

//! returns the owner hashdecl for a symbolic hashdecl type parameter, or nullptr if the type is not a hashdecl type parameter
/** @since %Qore 3.0
 */
DLLEXPORT const TypedHashDecl* qore_type_get_type_parameter_owner_hashdecl(const QoreTypeInfo* ti);

//! returns the zero-based index for a symbolic type parameter, or (size_t)-1 if the type is not a type parameter
/** @since %Qore 3.0
 */
DLLEXPORT size_t qore_type_get_type_parameter_index(const QoreTypeInfo* ti);

//! returns the name for a symbolic type parameter, or nullptr if the type is not a type parameter
/** @since %Qore 3.0
 */
DLLEXPORT const char* qore_type_get_type_parameter_name(const QoreTypeInfo* ti);

//! returns true if the symbolic type parameter also accepts NOTHING
/** @since %Qore 3.0
 */
DLLEXPORT bool qore_type_parameter_accepts_nothing(const QoreTypeInfo* ti);

//! returns true if the type is a union type (union<T1, T2, ...>)
/** @since %Qore 3.0
*/
DLLEXPORT bool qore_type_is_union(const QoreTypeInfo* ti);

//! returns a new vector of member types for a union type, or nullptr if not a union type
/** @note the caller owns the vector returned and must delete it
    @since %Qore 3.0
*/
DLLEXPORT type_vec_t* qore_type_get_union_member_types(const QoreTypeInfo* ti);

//! Returns true if code running with the given parse options may use code in the given functional domain
/** This is the rule the parser applies to a builtin function, method or class named in source code: the parse
    options must not restrict a domain they can restrict (for example \c FILESYSTEM is restricted by
    \c PO_NO_FILESYSTEM), and they must allow every domain that has to be allowed explicitly (for example
    \c DEBUGGER, allowed by \c PO_ALLOW_DEBUGGER).

    @param po the parse options of the code
    @param domain the functional domain bits (\c QDOM_*)

    @since %Qore 3.0
*/
DLLEXPORT bool qore_parse_options_allow_domain(const QoreParseOptions& po, int64 domain);

//! Refuses a call of code in a functional domain of a class whose owning Program has been deleted
/** A class without a source Program (as a builtin class that was added to the namespace of a Program at run time)
    is owned by the Program of the namespace that declared it, whose options apply to the calls of its code.  Once
    that namespace is destroyed with the Program, the class has no Program to decide such a call against: a call of
    code of the class that has a functional domain is refused, as a direct call of a method of the class is
    (\c PROGRAM-ERROR; see also a class copied into another namespace, which keeps the namespace that declared it).

    @param cls the class whose code is called
    @param domain the functional domains of the code called; nothing is refused if 0
    @param xsink raises \c PROGRAM-ERROR if the call is refused

    @return 0 if the call is not refused, -1 if it is (exception raised)

    @since %Qore 3.0
*/
DLLEXPORT int qore_class_check_deleted_owner(const QoreClass& cls, int64 domain, ExceptionSink* xsink);

//! Returns the description of functional domains for the error of code that may not use them
/** Each domain is named with the parse option that restricts it, or that has to allow it, for example
    \c "FILESYSTEM (restricted by PO_NO_FILESYSTEM)" or \c "DEBUGGER (requires PO_ALLOW_DEBUGGER)", as the errors of
    the sandboxing restrictions name them (qore#152)

    @param domain the functional domain bits (\c QDOM_*) to describe, normally those that the code may not use

    @since %Qore 3.0
*/
DLLEXPORT std::string qore_describe_functional_domains(int64 domain);

//! Returns the namespace in a Program's namespace tree that corresponds to a namespace, or nullptr if there is none
/** A class, typed hash or enum declared in one Program and inherited by or imported into another keeps referring
    to the namespace where it was declared, which belongs to the declaring Program (or to the system namespace).
    Navigation from such a symbol reached in \a pgm must stay in \a pgm's namespace tree: this function returns
    \a ns itself if it belongs to \a pgm's tree, otherwise the namespace with the same path in \a pgm's tree, or
    nullptr if \a pgm has no namespace with that path.

    @since %Qore 3.0
*/
DLLEXPORT const QoreNamespace* qore_program_find_namespace(const QoreProgram& pgm, const QoreNamespace& ns);

//! Returns the namespace in a Program's namespace tree that corresponds to the namespace that declared a class
/** As qore_program_find_namespace() for the namespace of the class, which is kept from being destroyed while it is
    looked up: it can belong to another Program than \a pgm (a class of another Program reached in \a pgm), which can
    destroy it in another thread (qore#8591).  The caller is in \a pgm (QoreExternalProgramContextHelper), which keeps
    the namespace returned, one of its own tree, from being destroyed while the caller is in it.

    @param pgm the Program to look the namespace up in; the caller is in it
    @param cls the class
    @param missing_path set to the path of the namespace of the class (with a leading \c "::") if \a pgm has no
    namespace with that path; left as it is if the class has no namespace

    @return the namespace in \a pgm, or nullptr if the class has no namespace (none, or the Program that owns it has
    been deleted) or if \a pgm has no namespace with its path (\a missing_path is set then)

    @since %Qore 3.0
*/
DLLEXPORT const QoreNamespace* qore_program_find_decl_namespace(const QoreProgram& pgm, const QoreClass& cls,
        std::string& missing_path);

//! Returns the namespace in a Program's namespace tree that corresponds to the namespace of a typed hash (hashdecl)
/** As qore_program_find_decl_namespace() for a class

    @since %Qore 3.0
*/
DLLEXPORT const QoreNamespace* qore_program_find_decl_namespace(const QoreProgram& pgm, const TypedHashDecl& th,
        std::string& missing_path);

//! Returns the namespace in a Program's namespace tree that corresponds to the namespace of an enum
/** As qore_program_find_decl_namespace() for a class

    @since %Qore 3.0
*/
DLLEXPORT const QoreNamespace* qore_program_find_decl_namespace(const QoreProgram& pgm, const QoreEnumDecl& ed,
        std::string& missing_path);

//! The privileges of code that enters a reflection API, captured before the API switches to the target's Program
/** Reflection APIs call, read, write and navigate code and data that may belong to another Program than the
    calling code's.  Every such entry point captures the caller first and then checks:
    - a call: the functional domain of the code called (builtin function or method variant, or the class of a
      constructor, copy method, destructor or method) must be allowed by the caller and by the target Program
      (allowsDomain()); a variant selected at run time is checked with QoreReflectionCallCheckHelper or the
      QoreExternalFunction::evalFunction() variant that takes the caller. All calls, including builtins that can
      construct Programs or enter user code, also require checkProgramAccess() permission. Class calls use
      checkClassCallAccess(), which also permits an exact public module class imported by the application caller
    - reading or writing a class's members or constants: the class's functional domain is checked in the same way
    - navigation and value access in another Program (checkProgramAccess()): allowed from that Program, from a
      Program that created it (directly or through Programs it created), or when the caller is at least as
      privileged as that Program. A user module can also reflect back into an enclosing caller through module
      contexts, up to and including the first non-module Program; restricting domains and sandbox identity are
      still checked, and this permission never crosses an intervening application Program

    See design/reflection-caller-privilege.md.

    @since %Qore 3.0
*/
class DLLEXPORT QoreReflectionCaller {
public:
    //! Classifies access by whether it can expose values or execute target code
    enum class Access {
        Structural,     //!< Declaration inspection only; explicitly-allowed domains are not compared
        Value,          //!< Read access to Program values (applies only to sandbox-governed code)
        MemberDefault,  //!< Member default and typed-hash initializer evaluation (base condition; retains the trusted user-module exception)
        Write,          //!< Write, call and object creation access (base condition: also enforced for PO-restricted callers)
    };

    //! Captures the Program, runtime parse options and governing sandbox manager of the current thread
    DLLEXPORT QoreReflectionCaller();

    //! Releases the captured sandbox manager reference
    DLLEXPORT ~QoreReflectionCaller();

    //! Returns the Program that the calling code runs in, or nullptr if the thread has no Program
    DLLEXPORT QoreProgram* getProgram() const;

    //! Returns the runtime parse options of the calling code
    DLLEXPORT QoreParseOptions getParseOptions() const;

    //! Returns true if both the caller and the target Program allow a functional domain
    /** @param domain the functional domain bits (\c QDOM_*)
        @param target the Program the code belongs to, or nullptr for code in no Program
        @param caller_refused if non-null, set to true if the caller's restrictions refuse the domain, false if only
        the target Program's restrictions do (only meaningful when the function returns false)
    */
    DLLEXPORT bool allowsDomain(int64 domain, const QoreProgram* target, bool* caller_refused = nullptr) const;

    //! Returns true if the caller, the target Program and the Program that owns a class allow a functional domain
    /** As allowsDomain(), for the code of a class: the Program that owns the class (its source Program, or the
        Program whose namespace a builtin class without one was added to) runs the code of the class, and its options
        apply to a call of it as well, also when it is not the target Program (the class of an object reached through
        a reflection object of another Program, or of no Program).  A class that no Program owns (a builtin class of
        the library or of a binary module) is checked as by allowsDomain().

        @param domain the functional domain bits (\c QDOM_*)
        @param cls the class whose code is called
        @param target the Program the reflection object belongs to, or nullptr
        @param caller_refused if non-null, set as by allowsDomain() (only meaningful when the function returns false)
        @param xsink for the release of the reference to the class's source Program, if one was taken; raises
        \c PROGRAM-ERROR if the Program that owned the class through its namespace has been deleted and \a domain is
        not 0 (see qore_class_check_deleted_owner()); must not be nullptr

        @since %Qore 3.0
    */
    DLLEXPORT bool allowsClassDomain(int64 domain, const QoreClass* cls, const QoreProgram* target,
            bool* caller_refused, ExceptionSink* xsink) const;

    //! Returns the runtime parse-option override that forces the caller's restrictions through a call
    /** The mask covers every functional domain the caller restricts and every explicitly-allowed domain the caller
        lacks; the value restricts the former and leaves the latter unallowed.  Applied as a runtime override
        (QoreReflectionCallCheckHelper) so it survives the Program-context switch a method call makes, the caller's
        restrictions are enforced on the call and its body on top of the target Program's own options.

        @param mask set to the override mask
        @param value set to the override value
    */
    DLLEXPORT void getCallRestrictionOverride(QoreParseOptions& mask, QoreParseOptions& value) const;

    //! Checks that the caller may navigate and read values in the target Program (Access::Value)
    /** For read and navigation access (Access::Structural, Access::Value), applies only to code that a sandbox
        governs (including restricted code whose sandbox manager is masked or absent; fails closed) (qore#7938);
        unsandboxed code is not refused cross-Program navigation or read access here (functional domain checks still
        apply via allowsDomain(), allowsClassDomain() and getCallRestrictionOverride()).  For writes, calls and object
        creation (Access::Write), and for member-default / typed-hash initializer evaluation (Access::MemberDefault),
        applies to parse-option-restricted code without a sandbox as well (the base condition; Access::MemberDefault
        retains the trusted user-module exception for explicitly-allowed domains).  When checked, allowed when the
        caller runs in the target Program, when the caller's Program created the target (directly or through Programs
        it created), or when the caller is at least as privileged as the target: its runtime parse options restrict no
        functional domain that the target allows, allow every domain that the target allows explicitly, and no sandbox
        manager governs the caller other than the target's own.  A caller restricted with PO_NO_EMBEDDED_LOGIC is never
        privileged for another Program that it did not create, except for Access::Structural (the declarations), unless
        the target is the Program of a module or the caller is library module code that reflects into its own caller.

        @param target the Program to navigate; nullptr is always allowed
        @param what a description of the access for the error message, e.g. "navigate the namespaces of"
        @param xsink raises \c REFLECTION-ACCESS-ERROR if the access is not allowed

        @return 0 if allowed, -1 if an exception was raised
    */
    DLLEXPORT int checkProgramAccess(const QoreProgram* target, const char* what, ExceptionSink* xsink) const;

    //! Checks cross-Program access for a particular reflection operation
    /** Uses the same creator, restricting-domain and sandbox rules as checkProgramAccess(). Structural access
        does not compare explicitly-allowed domains. MemberDefault retains that exception only for user-module
        callers, so DataProvider can evaluate defaults in Programs using injection or debugging.

        @par Example
        An order-schema browser uses Access::Structural to inspect field declarations in a customer's Program.
        Reading that Program's order objects or calling its functions instead requires Access::Value.

        @note Structural permission does not authorize initializer evaluation or state access.
        @param target the target Program; nullptr is always allowed
        @param what the operation description for the error message
        @param access the operation's access class
        @param xsink raises \c REFLECTION-ACCESS-ERROR if access is denied
        @return 0 if allowed, -1 if an exception was raised
        @throw REFLECTION-ACCESS-ERROR the caller is not authorized for the requested operation
        @since %Qore 3.0
    */
    DLLEXPORT int checkProgramAccess(const QoreProgram* target, const char* what, Access access,
        ExceptionSink* xsink) const;

    //! Checks access to the Program of a class called through reflection
    /** In addition to full Program access, a user module may call an exact public user-module class imported
        by its first enclosing application Program. This grants no access to other symbols or Program state.
        Restricting domains, sandbox identity, and the separate class/variant domain checks still apply.

        @par Example
        DataProvider constructs a provider class exported by another module that the application has loaded.

        @param cls the class being called
        @param target the Program of the reflection handle; nullptr is always allowed
        @param xsink raises \c REFLECTION-ACCESS-ERROR if access is denied
        @return 0 if allowed, -1 if an exception was raised
        @throw REFLECTION-ACCESS-ERROR neither full Program access nor the exact class import permits the call
        @since %Qore 3.0
    */
    DLLEXPORT int checkClassCallAccess(const QoreClass* cls, const QoreProgram* target, ExceptionSink* xsink) const;

    //! Returns true if the language's member access applies to the caller's read and navigation reflection operations
    /** It applies only to restricted code that a sandbox governs: code that a sandbox refusing uncontrolled APIs
        governs (a restricting sandbox), also through a policy barrier or in a system-policy capability, and code of a
        Program that restricted code created (fails closed); other code — including code governed by a trusted
        (governed) sandbox (one that allows uncontrolled APIs, with or without restricting parse options) and code
        restricted only by parse options without a sandbox (qore#7938) — may read every member of a class through
        reflection, whatever its access.  Writes, calls and object creation use appliesWriteMemberAccess().

        @since %Qore 3.0
    */
    DLLEXPORT bool appliesMemberAccess() const;

    //! Returns true if the language's member access applies to the caller's write, call and object-creation reflection operations
    /** Applies whenever appliesMemberAccess() is true, or whenever the caller's runtime parse options restrict any
        functional domain (other than \c QDOM_IN_MODULE) (qore#7938).

        @since %Qore 3.0
    */
    DLLEXPORT bool appliesWriteMemberAccess() const;

    //! Checks that the caller may read an element of a class that is not public
    /** For callers to which read member access applies (appliesMemberAccess()), the same rules as in the
        language: a \c private element can be used from the class that declares it and the classes in its hierarchy
        (its subclasses, and the classes it inherits), and a \c private:internal element only from the class that
        declares it; the class context is the one of the code that called the reflection API.  Other callers may read
        any element.

        @par Example
        Code that a sandbox governs reads a \c private:internal static member of a trusted module's class with
        \c StaticMember::getValue(): the check refuses it, as the language refuses it, also from a subclass.

        @param cls the class that declares the element
        @param access the access of the element
        @param kind the kind of element for the error message, e.g. \c "member" or \c "method"
        @param name the name of the element
        @param xsink raises \c REFLECTION-ACCESS-ERROR if the access is not allowed

        @return 0 if allowed, -1 if an exception was raised

        @throw REFLECTION-ACCESS-ERROR the element is not public, and the language would not allow the caller to use
        it

        @since %Qore 3.0
    */
    DLLEXPORT int checkClassElementAccess(const QoreClass* cls, ClassAccess access, const char* kind,
            const char* name, ExceptionSink* xsink) const;

    //! Checks that the caller may write, call or construct a non-public element of a class
    /** As checkClassElementAccess(), using appliesWriteMemberAccess() so code restricted by functional-domain parse
        options without a sandbox cannot mutate non-public members or invoke non-public methods (qore#7938).

        @since %Qore 3.0
    */
    DLLEXPORT int checkClassElementWriteAccess(const QoreClass* cls, ClassAccess access, const char* kind,
            const char* name, ExceptionSink* xsink) const;

    //! Returns true if an element (a method or a member) of a class can be read on an object through reflection
    /** The object must be valid and have \a cls in its class hierarchy.  An element of a class that the object's
        class reaches only through a class inherited with \c private:internal below the object's own class is
        reachable as the language makes it reachable: for callers to which the language's member access applies
        (appliesMemberAccess()), only from the class context of the class on that \c private:internal path (the
        class that inherits \a cls with \c private:internal, or a class between it and \a cls); an element of a class
        that the object's class inherits privately (\c private, directly or through a class that it inherits) is
        reachable for those callers only from a class context in the object's hierarchy, as the language refuses it
        outside (\c BASE-CLASS-IS-PRIVATE; issue #6613); other callers may use every element of the object's
        hierarchy, as they may use every element whatever its access (issue #6644)

        @param obj the object
        @param cls the class that declares the element

        @since %Qore 3.0
    */
    DLLEXPORT bool canUseObjectElementClass(const QoreObject& obj, const QoreClass& cls) const;

    //! As canUseObjectElementClass(), for writes and method calls (uses appliesWriteMemberAccess()) (qore#7938)
    /** @since %Qore 3.0
    */
    DLLEXPORT bool canUseObjectElementClassForWrite(const QoreObject& obj, const QoreClass& cls) const;

    //! Returns true if the export boundary of a user module limits the caller's read/navigation reflection on a target Program
    /** It applies to callers to which read member access applies (appliesMemberAccess()), for a target
        that is a user module Program (\c PO_IN_MODULE) other than the caller's own Program: such a caller sees only
        what the module exports to the Programs that import it.  Other callers see every declaration.

        @param target the Program of the declarations; nullptr never limits the caller

        @since %Qore 3.0
    */
    DLLEXPORT bool appliesModuleExports(const QoreProgram* target) const;

    //! As appliesModuleExports(), for writes, calls and object creation (uses appliesWriteMemberAccess()) (qore#7938)
    /** @since %Qore 3.0
    */
    DLLEXPORT bool appliesWriteModuleExports(const QoreProgram* target) const;

    //! Returns true if the caller may see a namespace of a target Program
    /** When the export boundary applies (appliesModuleExports()), every namespace from \a ns to the root namespace
        must be the root namespace, a builtin namespace, a \c public namespace, or a namespace that the target
        imported from another module (which that module exported).

        @param target the Program that \a ns belongs to
        @param ns the namespace; nullptr is always visible

        @since %Qore 3.0
    */
    DLLEXPORT bool canSeeNamespace(const QoreProgram* target, const QoreNamespace* ns) const;

    //! As canSeeNamespace(), for writes, calls and object creation (qore#7938)
    /** @since %Qore 3.0
    */
    DLLEXPORT bool canSeeNamespaceForWrite(const QoreProgram* target, const QoreNamespace* ns) const;

    //! Returns true if the caller may see a declaration in a namespace of a target Program
    /** When the export boundary applies (appliesModuleExports()), the declaration must be exported (\c public or
        builtin; a public declaration that the target imported from another module is exported by that module), and
        its namespace must be visible (canSeeNamespace()).

        @par Example
        A sandboxed Program that holds an object a module created looks up the module's functions through
        \c Class::getClass(obj).getNamespace(): it sees the functions the module declares \c public, not the others.

        @param target the Program that the declaration belongs to
        @param ns the namespace that holds the declaration, or nullptr if it is not known (only the declaration
        itself is checked then)
        @param exported true if the declaration is \c public or builtin

        @since %Qore 3.0
    */
    DLLEXPORT bool canSeeDeclaration(const QoreProgram* target, const QoreNamespace* ns, bool exported) const;

    //! As canSeeDeclaration(), for writes, calls and object creation (qore#7938)
    /** @since %Qore 3.0
    */
    DLLEXPORT bool canSeeDeclarationForWrite(const QoreProgram* target, const QoreNamespace* ns, bool exported) const;

    //! Returns true if the caller may see a class
    /** The class is checked against the Program that declares it (a class imported into another Program keeps
        its declaring Program and namespace), or against \a target if it has none; builtin classes are always
        visible.  See canSeeDeclaration().  The Program that declares the class is read under the lock of the class,
        and its namespace is walked while that Program cannot destroy it, as another thread can delete them: a
        Program that is being deleted decides as it did while alive.  A public class whose namespace has been cleared
        is visible; one whose namespace the calling thread cannot enter is not.

        @param target the Program of the reflection handle
        @param cls the class; nullptr is always visible

        @since %Qore 3.0
    */
    DLLEXPORT bool canSeeClass(const QoreProgram* target, const QoreClass* cls) const;

    //! As canSeeClass(), for writes, calls and object creation (qore#7938)
    /** @since %Qore 3.0
    */
    DLLEXPORT bool canSeeClassForWrite(const QoreProgram* target, const QoreClass* cls) const;

    //! Returns true if the caller may see a variant of a function of a target Program
    /** When the export boundary applies (appliesModuleExports()), a user variant must be \c public: a function
        that a module declares with \c public and private variants exports only its public ones, which are all that
        an importer of the module sees and calls.  Builtin variants are always visible.

        @param target the Program that the function belongs to
        @param v the variant of a function (not of a class method)

        @since %Qore 3.0
    */
    DLLEXPORT bool canSeeVariant(const QoreProgram* target, const QoreExternalVariant* v) const;

    //! As canSeeVariant(), for calls (qore#7938)
    /** @since %Qore 3.0
    */
    DLLEXPORT bool canSeeVariantForWrite(const QoreProgram* target, const QoreExternalVariant* v) const;

    //! Raises \c REFLECTION-ACCESS-ERROR for a declaration that a module does not export to the caller
    /** @param visible the result of canSeeDeclaration() or canSeeClass(); no exception is raised if true
        @param kind the kind of declaration for the error message, e.g. \c "function" or \c "class"
        @param name the name of the declaration
        @param xsink raises \c REFLECTION-ACCESS-ERROR if \a visible is false

        @return 0 if \a visible, -1 if an exception was raised

        @throw REFLECTION-ACCESS-ERROR the declaration belongs to a user module that does not export it, and the
        caller is a Program that a sandbox governs (or, for writes and calls, a Program with restricting parse options)

        @since %Qore 3.0
    */
    DLLEXPORT int checkModuleExport(bool visible, const char* kind, const char* name, ExceptionSink* xsink) const;

    //! Returns the application Program that the calling library module code runs for, or nullptr
    /** When the caller runs in the Program of a library module (one found in the module path), returns the first
        Program that is not a user module's that the module code was called from on the current thread, reached only
        through the contexts of library module code (the walk that checkProgramAccess() makes for a module reflecting
        back into its caller).  The Program is taken from the thread's call chain only.

        Fails closed: returns nullptr for a caller that is not library module code, while a module is initialized or
        its init or del closure runs (also if this could not be recorded), if module code that is not library code is
        reached first, and if no such Program is on the call chain (a thread that module code started, for example).

        @par Example
        DataProvider's \c HashDataType::addField() evaluates the default value of a typed hash member that a
        sandboxed Program declares and passes to it: the sandboxed Program is the one returned, so the typed hash is
        decided on what that Program could name in the language (qore#7154).

        @param xsink a cancellation of the thread during the walk is raised here

        @since %Qore 3.0
    */
    DLLEXPORT const QoreProgram* getModuleCallerProgram(ExceptionSink* xsink) const;

private:
    int checkProgramAccess(const QoreProgram* target, const char* what, Access access, ExceptionSink* xsink,
        const QoreClass* cls) const;
    int checkClassElementAccessImpl(const QoreClass* cls, ClassAccess access, const char* kind, const char* name,
        bool enforce, ExceptionSink* xsink) const;
    bool canUseObjectElementClassImpl(const QoreObject& obj, const QoreClass& cls, bool enforce) const;
    bool appliesModuleExportsImpl(const QoreProgram* target, bool enforce) const;
    bool canSeeClassImpl(const QoreProgram* target, const QoreClass* cls, bool enforce) const;

    QoreProgram* pgm;
    qore_program_id_t pgm_id;
    QoreParseOptions po;
    //! the sandbox manager that governs the caller (referenced), or nullptr
    class QoreSandboxManager* sm;
    //! the class context of the calling code, or nullptr
    const class qore_class_private* caller_class;
    //! true if the language's member access applies to reads and navigation (see appliesMemberAccess())
    bool member_access;
    //! true if the language's member access applies to writes, calls and object creation (see appliesWriteMemberAccess())
    bool write_member_access;

    QoreReflectionCaller(const QoreReflectionCaller&) = delete;
    QoreReflectionCaller& operator=(const QoreReflectionCaller&) = delete;
};

//! Checks a variant selected at run time against the caller and the target Program while the object exists
/** While the object exists, the runtime parse options of the current thread are the caller's
    restriction override (QoreReflectionCaller::getCallRestrictionOverride()), so the functional domain of a builtin method variant selected for
    the arguments of a call made through reflection is checked against the caller and the target Program.

    A call that runs code of another Program is also recorded as a lent Program call by the entry into the Program
    (QoreExternalProgramContextHelper), which must be created before the call runs code there.

    @since %Qore 3.0
*/
class DLLEXPORT QoreReflectionCallCheckHelper {
public:
    //! Sets the runtime parse options for checking a call into \a target on behalf of \a caller
    DLLEXPORT QoreReflectionCallCheckHelper(const QoreReflectionCaller& caller, const QoreProgram* target);

    //! Sets the runtime parse options for checking a call of the code of the class \a cls into \a target
    /** As the other constructor; in addition, if \a cls is owned by \a target without a source Program (a builtin
        class added to the namespace of \a target at run time) and the caller runs in another Program, the runtime
        parse options are switched to those of \a target, with the caller's restrictions applied, as a direct call of
        a method of the class from another Program switches them: the reflection API enters \a target before the
        call, so the call itself makes no such switch.

        @since %Qore 3.0
    */
    DLLEXPORT QoreReflectionCallCheckHelper(const QoreReflectionCaller& caller, const QoreProgram* target,
            const QoreClass* cls);

    //! Restores the runtime parse options
    DLLEXPORT ~QoreReflectionCallCheckHelper();

private:
    void* priv = nullptr;

    QoreReflectionCallCheckHelper(const QoreReflectionCallCheckHelper&) = delete;
    QoreReflectionCallCheckHelper& operator=(const QoreReflectionCallCheckHelper&) = delete;
};

#endif
