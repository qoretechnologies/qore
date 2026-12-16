/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    TypedHashDecl.h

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

#ifndef _QORE_TYPEDHASHDECL_H

#define _QORE_TYPEDHASHDECL_H

#include <qore/common.h>

// forward references
class typed_hash_decl_private;
class QoreExternalMemberBase;
class QoreExternalProgramLocation;
class QoreProgram;
class QoreHashNode;
class QoreTypeInfo;
class ExceptionSink;
class QoreNamespace;

//! defined if TypedHashDecl::createRuntime(), addRuntimeMember(), sealRuntime(), isRuntime() and getRuntimeCount() are available (qore#2152)
#define _QORE_HAS_RUNTIME_HASHDECL 1

//! defined if TypedHashDecl::getProgramDepRef() is available (qore#8591)
#define _QORE_HAS_TYPED_HASH_DECL_PROGRAM_DEP_REF 1

//! typed hash declaration
/** @since %Qore 0.8.13
 */
class TypedHashDecl {
    friend class typed_hash_decl_private;

public:
    DLLEXPORT TypedHashDecl(const char* name, const char* path);

    DLLEXPORT TypedHashDecl(const TypedHashDecl& old);

    //! returns the type info object for the hashdecl
    DLLEXPORT const QoreTypeInfo* getTypeInfo(bool or_nothing = false) const;

    //! Takes a reference to the hashdecl, which keeps it, with its members and types, until deref() releases it
    /** A hashdecl is released with the last reference, also after the Program that declared it has been deleted,
        as when a hash of its type or a reflection handle keeps it

        @since %Qore 3.0
    */
    DLLEXPORT void ref() const;

    //! Releases a reference taken with ref(); the hashdecl is deleted with its last reference
    /** @since %Qore 3.0
    */
    DLLEXPORT void deref() const;

    //! returns the type info object for a parameterized form of this hashdecl
    /** @param type_args the concrete type arguments for the hashdecl
        @param or_nothing if true, the type also accepts NOTHING

        @return the type info object for the parameterized hashdecl, or nullptr if the type arguments are invalid

        @since %Qore 3.0
    */
    DLLEXPORT const QoreTypeInfo* getTypeInfo(const type_vec_t& type_args, bool or_nothing = false) const;

    //! returns the parameterized form of this hashdecl
    /** @param type_args the concrete type arguments for the hashdecl

        @return the parameterized hashdecl, or nullptr if the type arguments are invalid

        @since %Qore 3.0
    */
    DLLEXPORT const TypedHashDecl* getParameterizedHashDecl(const type_vec_t& type_args) const;

    //! adds a type parameter to a built-in hashdecl
    /** @param param the type parameter name

        @note This method is intended for use by system hashdecls only

        @since %Qore 3.0
    */
    DLLEXPORT void addTypeParameter(const char* param);

    //! adds a type parameter with a default type to a built-in hashdecl
    /** @param param the type parameter name
        @param default_type the default type argument used when the type argument is omitted

        @note This method is intended for use by system hashdecls only

        @since %Qore 3.0
    */
    DLLEXPORT void addTypeParameter(const char* param, const char* default_type);

    //! adds a type parameter with an optional default type and bound
    /** @param param the type parameter name
        @param default_type the default type argument used when the type argument is omitted, or nullptr
        @param bound_type the upper bound type that type arguments must satisfy, or nullptr

        @note This method is intended for use by system hashdecls only

        @since %Qore 3.0
    */
    DLLEXPORT void addTypeParameter(const char* param, const char* default_type, const char* bound_type);

    //! returns the default type for a built-in hashdecl type parameter, if any
    /** @param index the type parameter index

        @return the default type argument string or nullptr if the parameter has no default or the index is invalid

        @note This method is intended for use by system hashdecls only

        @since %Qore 3.0
    */
    DLLEXPORT const char* getTypeParameterDefaultType(size_t index) const;

    //! returns the bound type for a built-in hashdecl type parameter, if any
    /** @param index the type parameter index

        @return the bound type string or nullptr if the parameter has no bound or the index is invalid

        @note This method is intended for use by system hashdecls only

        @since %Qore 3.0
    */
    DLLEXPORT const char* getTypeParameterBoundType(size_t index) const;

    //! returns true if this hashdecl declares formal type parameters
    /** @since %Qore 3.0
    */
    DLLEXPORT bool hasTypeParameters() const;

    //! returns the number of formal type parameters declared by this hashdecl
    /** @since %Qore 3.0
    */
    DLLEXPORT size_t getTypeParameterCount() const;

    //! returns the name of the formal type parameter at the given index, or nullptr if the index is invalid
    /** @param index the zero-based type parameter index

        @return the formal type parameter name, or nullptr if the index is invalid

        @since %Qore 3.0
    */
    DLLEXPORT const char* getTypeParameterName(size_t index) const;

    //! returns the number of built-in hashdecl type parameters that do not have defaults
    /** @note This method is intended for use by system hashdecls only

        @since %Qore 3.0
    */
    DLLEXPORT size_t getTypeParameterRequiredCount() const;

    //! returns symbolic type information for a built-in hashdecl type parameter
    /** @param index the type parameter index
        @param name the type parameter name
        @param or_nothing if true, the type also accepts NOTHING

        @return symbolic type information for the type parameter

        @note This method is intended for use by system hashdecls only

        @since %Qore 3.0
    */
    DLLEXPORT const QoreTypeInfo* getTypeParameterType(size_t index, const char* name,
        bool or_nothing = false) const;

    //! adds an element to a built-in hashdecl
    /** A runtime hashdecl (see createRuntime()) is never changed by this method: its members are added with
        addRuntimeMember() only, and it is refused here (and nothing is changed) in every build.
    */
    DLLEXPORT void addMember(const char* name, const QoreTypeInfo* memberTypeInfo, QoreValue init_val);

    //! creates an empty hashdecl for runtime construction from field metadata (qore#2152)
    /** The hashdecl is in no namespace, belongs to no module and has no registry entry; its identity is allocated here,
        so every call returns a hashdecl that is distinct from every other one, also when the label and the members
        are the same, and no value of it is assignable to the type of another hashdecl.  Add its members with
        addRuntimeMember(), then call sealRuntime(); only a sealed hashdecl may be used.

        @return a hashdecl with one reference, which the caller owns: release it with deref(), or give it to an owner
        that takes its own reference first

        @param label a label for diagnostics; it is not a symbol name and it is not unique
    */
    DLLEXPORT static TypedHashDecl* createRuntime(const char* label);

    //! seals a runtime hashdecl: no member can be added afterwards
    /** @param xsink \c HASHDECL-ERROR is raised if the hashdecl is not a runtime hashdecl or is sealed already
        @return 0 for success, -1 if an exception was raised
    */
    DLLEXPORT int sealRuntime(ExceptionSink* xsink);

    //! returns true for a hashdecl created with createRuntime(), which is unnamed: it cannot be found by name, so a
    //! value or handle of it cannot be serialized by name
    DLLEXPORT bool isRuntime() const;

    //! returns the number of runtime hashdecls that exist now (created with createRuntime() and not yet destroyed)
    /** This is a diagnostic: a count that grows without bound while the program creates a hashdecl per schema shows
        that something keeps runtime hashdecls alive.
    */
    DLLEXPORT static uint64_t getRuntimeCount();

    //! returns the number of runtime hashdecls that exist now and that code of the given Program created
    /** The Program that creates a runtime hashdecl is the one that runs the code calling createRuntime(); a hashdecl
        created by a thread that runs no Program counts for none.  A hashdecl counts for its creator while it lives,
        also after that Program is deleted.  It has a name of its own, as a second overload of getRuntimeCount() would
        make a pointer to the function ambiguous.

        @param pgm the Program, or nullptr for none

        @return the count of the Program (0 for nullptr)

        @since %Qore 3.0 (qore#8764)
    */
    DLLEXPORT static uint64_t getProgramRuntimeCount(const QoreProgram* pgm);

    //! adds a member to a hashdecl created at runtime from field metadata; the hashdecl keeps the declarations that
    //! the type refers to for as long as it lives (qore#2152)
    /** @param name the name of the member, which must not be empty or a member already
        @param memberTypeInfo the type of the member
        @param xsink \c HASHDECL-ERROR is raised if the hashdecl is not a runtime hashdecl, is sealed, or the name is
        empty or a member already; nothing is changed then
        @return 0 for success, -1 if an exception was raised
    */
    DLLEXPORT int addRuntimeMember(const char* name, const QoreTypeInfo* memberTypeInfo, ExceptionSink* xsink);

    //! returns the name of the typed hash
    DLLEXPORT const char* getName() const;

    //! returns true if the typed hash is a builtin typed hash
    DLLEXPORT bool isSystem() const;

    //! returns true if the typed hash has the public (export) flag set
    /** @since %Qore 0.9.3
    */
    DLLEXPORT bool isPublic() const;

    //! Finds the given local member or returns nullptr
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreExternalMemberBase* findLocalMember(const char* name) const;

    //! returns the source location of the typed hash (hashdecl) definition
    /** @since %Qore 0.9
    */
    DLLEXPORT const QoreExternalProgramLocation* getSourceLocation() const;

    //! Returns the Program owning this declaration's namespace
    /** @return the owning %Program, or @c nullptr for a declaration in the static system namespace,
        one not yet assigned to a namespace, or one that outlived its namespace

        A copied or imported declaration belongs to the receiving %Program. This includes copies of
        builtin declarations; isSystem() does not imply a process-wide lifetime.

        @note The returned pointer is borrowed. Call this while the declaration and its namespace are
        alive, and synchronize cached uses with qore_register_program_cleanup_callback(). This method
        neither retains the %Program nor makes a stale declaration pointer safe to dereference.

        @par Example
        A language bridge can associate a generated record type with this %Program and invalidate its
        declaration handle in the %Program cleanup callback, before the namespace data is freed.

        @since %Qore 3.0
    */
    DLLEXPORT QoreProgram* getProgram() const;

    //! Returns the Program owning this declaration's namespace with a dependency reference for the caller
    /** Unlike getProgram(), the returned %Program is retained: its object stays allocated until the caller releases
        the reference with QoreProgram::depDeref(), also when the %Program is deleted in another thread meanwhile.  The
        reference is taken under the lock that is held while the namespace is destroyed, so the %Program cannot be
        freed between the lookup and the reference.  This holds for a %Program that destroys its namespaces before its
        last dependency reference is released, as one does that is cleared (QoreProgram::deref(ExceptionSink*),
        QoreProgram::waitForTerminationAndDeref()); a %Program released with QoreProgram::deref() without being
        cleared keeps its namespaces (qore#8902).

        @return the owning %Program with a dependency reference that the caller must release with
        QoreProgram::depDeref(), or @c nullptr (and no reference) for a declaration in the static system namespace,
        one not yet assigned to a namespace, or one that outlived its namespace

        @note A dependency reference keeps the %Program object allocated, not its namespaces or declarations: to read
        them, enter the %Program (QoreExternalProgramContextHelper), which fails if the %Program is being deleted.

        @par Example
        @code{.cpp}
// releases the dependency reference when it goes out of scope, also when an exception is thrown
struct ProgramDepRefHolder {
    QoreProgram* pgm;
    ~ProgramDepRefHolder() {
        if (pgm) {
            pgm->depDeref();
        }
    }
};

ProgramDepRefHolder h{hashdecl->getProgramDepRef()};
if (h.pgm) {
    // the Program object is safe to use here, also if it is deleted in another thread
    bool in_module = h.pgm->getParseOptions().hasAny(QoreParseOptions(PO_IN_MODULE));
}
        @endcode

        @since %Qore 3.0
    */
    DLLEXPORT QoreProgram* getProgramDepRef() const;

    //! returns the full namespace path of the class
    /** @param anchored if true then the path will always be prefixed by "::" for the unnamed root namespace

        @since %Qore 0.9
    */
    DLLEXPORT std::string getNamespacePath(bool anchored = false) const;

    //! returns true if the hashdecl passed as an arugment is equal to this hashdecl
    /**
        @since %Qore 0.9
    */
    DLLEXPORT bool equal(const TypedHashDecl* other) const;

    //! Returns the module name the class was loaded from or nullptr if it is a builtin class
    /** @since %Qore 0.9
    */
    DLLEXPORT const char* getModuleName() const;

    //! Returns the namespace owning the typed hash declaration
    /** @return the owning namespace, or @c nullptr if there is none

        @note the namespace is destroyed with the %Program that owns it (getProgram()), possibly in another thread,
        while the typed hash declaration, or a copy of it in another %Program, is still in use: the caller uses the
        namespace returned only while it keeps that %Program from being destroyed, for example from code running in it

        @since %Qore 0.9.4
    */
    DLLEXPORT const QoreNamespace* getNamespace() const;

    //! Performs a runtime cast and returns a typed hash if the has passed is compatible
    /** The caller owns any reference retuned.  Throws a %Qore-language exception if the hash is not compatible with
        with the typed hash

        @since %Qore 0.9.5
    */
    DLLEXPORT QoreHashNode* doRuntimeCast(const QoreHashNode* h, ExceptionSink* xsink) const;

    //! Performs a runtime cast with values from the override hash taking precedence
    /** @param h the base initializer hash
        @param overrides initializer values that take precedence over values in \a h
        @param xsink the exception sink

        @return a new typed hash; the caller owns the returned reference

        This is equivalent to calling doRuntimeCast() with the result of adding \a overrides to \a h, but avoids
        constructing the intermediate hash.

        @since %Qore 3.0
    */
    DLLEXPORT QoreHashNode* doRuntimeCastWithOverrides(const QoreHashNode* h, const QoreHashNode* overrides,
            ExceptionSink* xsink) const;

    //! Returns the parent hashdecl if this hashdecl inherits from another, or nullptr if none
    /** @return the parent hashdecl or nullptr

        @since %Qore 3.0
    */
    DLLEXPORT const TypedHashDecl* getParentHashDecl() const;

    //! Returns true if this hashdecl inherits from the given hashdecl
    /** @param parent the hashdecl to check for inheritance

        @return true if this hashdecl is a descendant of the given hashdecl, false otherwise

        @since %Qore 3.0
    */
    DLLEXPORT bool inheritsFrom(const TypedHashDecl* parent) const;

    //! Sets the parent hashdecl for system hashdecl inheritance
    /** @param parent the parent hashdecl

        @note This method is intended for use by system hashdecls only

        @since %Qore 3.0
    */
    DLLEXPORT void setParent(const TypedHashDecl* parent);

protected:
    //! deletes the object and frees all memory
    DLLEXPORT ~TypedHashDecl();

private:
    DLLEXPORT TypedHashDecl(typed_hash_decl_private* p);

    typed_hash_decl_private* priv;
};

//! allows for temporary storage of a TypedHashDecl pointer
/** @since %Qore 0.8.13
 */
class TypedHashDeclHolder {
public:
    //! creates the object
    DLLLOCAL TypedHashDeclHolder(TypedHashDecl* thd) : thd(thd) {
    }

    //! deletes the TypedHashDecl object if still managed
    DLLEXPORT ~TypedHashDeclHolder();

    //! implicit conversion to TypedHashDecl*
    DLLLOCAL TypedHashDecl* operator*() const {
        return thd;
    }

    //! implicit conversion to TypedHashDecl*
    DLLLOCAL TypedHashDecl* operator->() const {
        return thd;
    }

    //! assign new TypedHashDecl value; any managed object is deleted if still managed
    DLLLOCAL TypedHashDecl* operator=(TypedHashDecl* nhd);

    //! releases the TypedHashDecl*
    DLLLOCAL TypedHashDecl* release() {
        auto rv = thd;
        thd = nullptr;
        return rv;
    }

private:
    //! the object being managed
    TypedHashDecl* thd;
};

//! Allows iteration of a hashdecl's members
class TypedHashDeclMemberIterator {
public:
    DLLEXPORT TypedHashDeclMemberIterator(const TypedHashDecl& thd);

    DLLEXPORT ~TypedHashDeclMemberIterator();

    DLLEXPORT bool next();

    DLLEXPORT const QoreExternalMemberBase& getMember() const;

    DLLEXPORT const char* getName() const;

private:
    class typed_hash_decl_member_iterator* priv;
};

//! StatInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclStatInfo;

//! DirStatInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclDirStatInfo;

//! FilesystemStatInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclFilesystemInfo;

//! DateTimeInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclDateTimeInfo;

//! IsoWeekInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclIsoWeekInfo;

//! CallStackInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclCallStackInfo;

//! QueueTryResult hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclQueueTryResult;

//! ChannelTryResult hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclChannelTryResult;

//! ExceptionInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclExceptionInfo;

//! StatementInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclStatementInfo;

//! StepInTargetInfo hashdecl, information about a call that a debugger can step into
DLLEXPORT extern const TypedHashDecl* hashdeclStepInTargetInfo;
//! the type of a statement that a stopped thread can jump to (DebugProgram::getJumpTargets(), qore#5566)
DLLEXPORT extern const TypedHashDecl* hashdeclJumpTargetInfo;

//! KeyValueInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclKeyValueInfo;

//! NetIfInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclNetIfInfo;
DLLEXPORT extern const TypedHashDecl* hashdeclScanStatsInfo;
DLLEXPORT extern const TypedHashDecl* hashdeclScanWaitInfo;

//! SourceLocationInfo hashdecl
DLLEXPORT extern const TypedHashDecl* hashdeclSourceLocationInfo;

//! ParseDiagnosticInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclParseDiagnosticInfo;

//! ParseDiagnosticSpanInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclParseDiagnosticSpanInfo;

//! ParseDiagnosticRelatedLocationInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclParseDiagnosticRelatedLocationInfo;

//! ParseDiagnosticEditInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclParseDiagnosticEditInfo;

//! ParseDiagnosticFixInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclParseDiagnosticFixInfo;

//! SerializationInfo hashdecl
/** @since %Qore 0.9
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSerializationInfo;

//! ObjectSerializationInfo hashdecl
/** @since %Qore 0.9
*/
DLLEXPORT extern const TypedHashDecl* hashdeclObjectSerializationInfo;

//! IndexedObjectSerializationInfo hashdecl
/** @since %Qore 0.9
*/
DLLEXPORT extern const TypedHashDecl* hashdeclIndexedObjectSerializationInfo;

//! HashSerializationInfo hashdecl
/** @since %Qore 0.9
*/
DLLEXPORT extern const TypedHashDecl* hashdeclHashSerializationInfo;

//! ListSerializationInfo hashdecl
/** @since %Qore 0.9.1
*/
DLLEXPORT extern const TypedHashDecl* hashdeclListSerializationInfo;

//! UrlInfo hashdecl
/** @since %Qore 0.9.3
*/
DLLEXPORT extern const TypedHashDecl* hashdeclUrlInfo;
DLLEXPORT extern const TypedHashDecl* hashdeclModuleParseOptionMaskInfo;

//! FtpResponseInfo hashdecl
/** @since %Qore 0.9.4
*/
DLLEXPORT extern const TypedHashDecl* hashdeclFtpResponseInfo;

//! FtpEntryInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclFtpEntryInfo;

//! ExtraPollFdInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclExtraPollFdInfo;

//! SocketPollInfo hashdecl
/** @since %Qore 0.9.11
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSocketPollInfo;

//! DatagramInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclDatagramInfo;

//! QuicGoawayStateInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclQuicGoawayStateInfo;

//! LingeringCloseInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclLingeringCloseInfo;

//! PipeInfo hashdecl
/** @since %Qore 1.12
*/
DLLEXPORT extern const TypedHashDecl* hashdeclPipeInfo;

//! SseMessageInfo hashdecl
/** @since %Qore 2.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSseMessageInfo;

//! PortRangeInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclPortRangeInfo;

//! FilesystemPathInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclFilesystemPathInfo;

//! FilesystemSecurityConfigInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclFilesystemSecurityConfigInfo;

//! NetworkSecurityConfigInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclNetworkSecurityConfigInfo;

//! SandboxConfigInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSandboxConfigInfo;

//! SocketPollOperationInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSocketPollOperationInfo;

//! HttpRedirectInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclHttpRedirectInfo;

//! SocketPollResultInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSocketPollResultInfo;

//! SocketPollStateInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSocketPollStateInfo;

//! EventPollInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclEventPollInfo;

//! TimerEventInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclTimerEventInfo;

//! RegexMatchInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclRegexMatchInfo;

//! FormatBounds hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclFormatBounds;

//! UnicodeByteOrderInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclUnicodeByteOrderInfo;

//! SqlMutationInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSqlMutationInfo;

//! SqlMutationEventInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSqlMutationEventInfo;

//! SqlMutationDecisionInfo hashdecl
/** @since %Qore 3.0
*/
DLLEXPORT extern const TypedHashDecl* hashdeclSqlMutationDecisionInfo;

#endif
