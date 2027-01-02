/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    Variable.h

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

#ifndef _QORE_VARIABLE_H
#define _QORE_VARIABLE_H

enum qore_var_t {
    VT_UNRESOLVED   = 1,
    VT_LOCAL        = 2,
    VT_GLOBAL       = 3,
    VT_CLOSURE      = 4,
    VT_LOCAL_TS     = 5,         // thread-safe variables, not closure-bound
    VT_IMMEDIATE    = 6,         // used in references with immediate variable storage
    VT_THREAD_LOCAL = 7
};

#include "qore/intern/RSet.h"
#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/VRMutex.h"
#include "qore/intern/QoreLValue.h"
#include "qore/intern/qore_var_rwlock_priv.h"
#include "qore/intern/QoreReferenceBind.h"
#include "qore/intern/QoreDebugLiveCount.h"
#include "qore/vector_set"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>
#include <type_traits>
#include <set>
#include <string>

// forward references
class Var;

//! returns true if the process-information variables of \a pgm hold only what was assigned to them in it: the
//! Program is restricted from external information and its variables were emptied (see Var::VK_PROCESS_INFO)
DLLLOCAL bool qore_process_info_program_holds_own_values(const QoreProgram* pgm);
class ScopedObjectCallNode;
class QoreSquareBracketsOperatorNode;
class QoreSquareBracketsRangeOperatorNode;
class QoreHashObjectDereferenceOperatorNode;
class RuntimeConfig;
struct QoreLValuePathKeys;
struct QoreWeakTargetHolder;
class QoreLValuePathKeyCache;
class QoreStorePathKeys;

union qore_gvar_ref_u {
    bool b;
    int64 i;
    double f;
    AbstractQoreNode* n;
    const QoreEnumMember* em;  //!< for enum member pointers (QV_Enum)
    uint64_t qv;               //!< for inline QoreValue bits (QV_Value)
    // note that the "readonly" flag is stored in bit 0 of this pointer - do not read directly
    size_t _refptr;

    DLLLOCAL void setPtr(Var* refptr, bool readonly = false) {
        _refptr = (size_t)refptr;
        if (readonly)
            _refptr |= 1;
    }

    DLLLOCAL Var* getPtr() const {
#ifndef HAVE_LLVM_BUG_22050
        // there is a bug in clang++ 3.5.[0|1] where the conditional expression below is executed with the opposite expressions
        // when compiled with -O1 or greater: http://llvm.org/bugs/show_bug.cgi?id=22050
        return (Var*)((_refptr & 1L) ? (_refptr ^ 1L) : _refptr);
#else
        return (Var*)(_refptr & (~1L));
#endif
    }

    DLLLOCAL bool isReadOnly() const {
        return _refptr & 1;
    }

    // checks if the reference can be written to, returns -1 if an exception was thrown
    DLLLOCAL int write(ExceptionSink* xsink) const;
};

//! Returns the current thread's value of the thread_local variable with the given serial (Var::tl_serial)
/** @param serial the serial of the variable
    @param pgm the Program owning the variable (Var::tl_pgm), for identification only
    @param pgm_id the ID of \a pgm
    @param lvar set to the thread's value
    @param is_new set to true if the thread had no value of the variable
*/
DLLLOCAL void get_thread_local_lvalue(uint64_t serial, const QoreProgram* pgm, qore_program_id_t pgm_id,
        QoreLValue<qore_gvar_ref_u>*& lvar, bool& is_new);
//! Returns the current thread's value of the thread_local variable with the given serial (Var::tl_serial), or
//! nullptr if the thread has none; never creates one (qore#5565)
/** A thread that has no value of the variable reads it as no value, which is the value that it would get
*/
DLLLOCAL const QoreLValue<qore_gvar_ref_u>* find_thread_local_lvalue(uint64_t serial);
//! Returns the Program owning a thread_local variable created now, which is the current Program, and its ID
DLLLOCAL const QoreProgram* qore_get_thread_local_var_owner(qore_program_id_t& pgm_id);

//! Returns true if the current thread is ending and releasing its thread-local values
DLLLOCAL bool thread_local_vars_finalizing();
//! Releases the value of every thread of the thread_local variable with the given serial; called when it is deleted
/** see ThreadLocalVarRegistry in lib/thread.cpp and design/program-teardown-lifetime.md
*/
DLLLOCAL void release_thread_local_var(uint64_t serial, ExceptionSink* xsink);
//! Returns a new serial for a thread_local variable; never 0 and never reused
DLLLOCAL uint64_t qore_get_next_thread_local_var_serial();

class LValueHelper;
class lvalue_ref;
class QoreVarInfo;
class qore_hash_private;
struct qore_list_private;
class LValueRemoveHelper;
class LocalVar;
class RSetHelper;
class QoreVarInfo;
struct LVPathStep;
class QoreMemberInfo;
enum class LVPathStepKind : uint8_t;

//! Takes a reference to a uniquely owned container; the caller protects its slot until this returns.
DLLLOCAL inline bool qore_try_ref_unique_container(QoreValue value, QoreValue& result) {
    if (!value.isPlainPointer() || (value.getType() != NT_LIST && value.getType() != NT_HASH)
            || !value.getInternalNode()->is_unique()) {
        return false;
    }
    result = value.refSelf();
    return true;
}

//! Reads a uniquely owned list or hash from a simple thread-local lvalue path (qore#7301).
/** Only a container that a weak reference designates already (qore#7318, qore#9670) is read; \a result is then a weak
    hold of it, as the lvalue helper gives the source of a weak assignment (qore#7405); true is also
    returned without a value when the release of the container read raises an exception in \a xsink
*/
DLLLOCAL bool qore_try_read_unique_weak_path(const struct LVPathStep* steps, size_t size,
        QoreValue& result, ExceptionSink* xsink);

//! Returns the class static variable named by a \c "ClassPath::varName" lvalue path in the given program
/** @param pgm the program whose namespace is searched
    @param full_name the lvalue path root name, in the runtime class-path form used by LVPathStep::name
    @param var_name set to the static variable's name if the path could be split

    @return the static variable, or nullptr if the path is invalid, the class is not in \a pgm, or the class
    hierarchy has no such static variable
*/
DLLLOCAL QoreVarInfo* qore_find_static_var_by_path(QoreProgram& pgm, const std::string& full_name,
        std::string& var_name);

//! Returns true if the code of \a writer may not change the state of a trusted module now (qore#5664)
/** The state of a trusted module is its public variables and the static members of its classes, which every
    Program importing the module shares; see qore_program_private::restrictsModuleVarWrites()

    @param writer the Program whose code writes, or nullptr if unknown, when the write is allowed
*/
DLLLOCAL bool qore_module_state_write_restricted(const QoreProgram* writer);

//! Raises \c MODULE-VARIABLE-READ-ONLY for a write to a trusted module's state
/** @param what what is written, ex: \c "public variable" or \c "static member"
    @param path the name of what is written
    @param module_name the module, or nullptr if unknown
*/
DLLLOCAL void qore_raise_module_state_read_only(ExceptionSink* xsink, const char* what, const char* path,
        const char* module_name);

//! Assigns a key of the hash or an element of the list that a local holds through a weak reference, as the AST
//! interpreter assigns it (qore#7299)
/** A write through a weak reference changes the container that the weak reference designates, which another owner
    holds and which is never copied for the write; the container is held by the lvalue while it is changed, as for
    every change through a weak reference (qore#7198).  The container stores of the IR interpreter and of native code,
    which read the container of a local and copy it if it is shared, call this when the container is shared, so that
    their own reference to the container of a weak reference, which they read with one (qore#7198), does not make
    them copy it and replace the weak reference with the copy.

    @param lv a local on the runtime stack (not a closure-bound one)
    @param container the list or hash read from the local
    @param key the key assigned, or nullptr to assign the element at \a index of a list
    @param index the index of the element of a list (negative indexes count from the end with
    \c PO_NEGATIVE_OFFSETS), if \a key is nullptr
    @param val the value assigned, borrowed: the assignment takes a reference of its own
    @param res if not nullptr, takes a reference to the value stored after a successful assignment: the value of the
    assignment, as the AST interpreter gives it (LValueHelper::getReferencedValue(); qore#7589)

    @return true if the local holds a weak reference to \a container, in which case the assignment was made or raised
    an exception in \a xsink; false if it does not, in which case nothing was done
*/
DLLLOCAL bool qore_weak_local_container_store(const LocalVar* lv, const AbstractQoreNode* container, const char* key,
        int64 index, const QoreValue& val, ExceptionSink* xsink, QoreValue* res = nullptr);

//! notes that the current thread wrote a variable watched by a data breakpoint (qore#5565)
/** Called by the write of a variable whose watched flag is set (Var::getLValueFlagged(), Var::removeIntern()) with
    the variable that holds the value; it never fails and never allocates; the thread compares the watches of the
    variable at its next debugger event (see design/debugger-data-breakpoints.md)
*/
DLLLOCAL void qore_data_watch_note_write(const Var* var);

//! notes that the current thread wrote a member of an object watched by a data breakpoint (qore#5565)
/** As qore_data_watch_note_object_write_pre() followed by qore_data_watch_publish_object_write(): for a write that
    is refused or already stored, and the deletion of the object
*/
DLLLOCAL void qore_data_watch_note_object_write(const QoreObject* obj);

//! the record of a write of a member of a watched object for the other Programs, made after the value is stored
//! (qore#5565; see qore_data_watch_note_object_write_pre())
struct DataWatchPendingNote {
    //! the object written, compared by address only, never dereferenced; nullptr if there is no record to make (a
    //! thread at the events of a Program with watches makes one only if another Program watches global variables or
    //! members when the write is noted)
    const QoreObject* obj = nullptr;
    //! the Program at whose debugger events the writer compares the watches of the object, compared by address only,
    //! or nullptr for a writer that cannot be stopped
    const QoreProgram* pgm = nullptr;
};

//! notes the write of a member of a watched object for the writing thread, before the value is stored (qore#5565)
/** Called with the write gate's test before the object's lock (qore_object_private::checkSharedChange()): a thread at
    the debugger events of a Program with watches compares the watches of the object at its next event, which comes
    after the store, also when the release of the replaced value runs code with events.  The record for the other
    Programs is returned, to be made with qore_data_watch_publish_object_write() once the value is stored, so that a
    comparison that it starts finds the new value; never fails and never allocates
*/
DLLLOCAL DataWatchPendingNote qore_data_watch_note_object_write_pre(const QoreObject* obj);

//! makes the record of qore_data_watch_note_object_write_pre() for the other Programs, after the value is stored
DLLLOCAL void qore_data_watch_publish_object_write(const DataWatchPendingNote& note);

// structure for global variables
class QoreTypeDeclRefs;
//! Deletes the references of Var::refTypeDecls() (qore#7680)
DLLLOCAL void qore_delete_type_decl_refs(QoreTypeDeclRefs* refs);

class Var : protected QoreReferenceCounter {
private:
    const QoreProgramLocation* loc;      // location of the initial definition
    QoreLValue<qore_gvar_ref_u> val;
    //! true if the variable refers to a variable in another Program (\a val holds \c QV_Ref)
    /** Set by the constructor and never changed, so, unlike the type of \a val, which every assignment of a value
        of another kind changes, it can be read without the variable's lock: by other threads, and by IR analysis
        and JIT compilation running in background threads
    */
    const bool is_ref = false;
    std::string name;
    std::string from_module;              // module that defined this variable
    mutable QoreVarRWLock rwl;
    QoreParseTypeInfo* parseTypeInfo = nullptr;
    // the types hold references to mortal derived types: a variable imported into another Program by reference can
    // outlive the Program that made them (issue #6419)
    QoreTypeRefSlot typeInfo;
    QoreTypeRefSlot refTypeInfo;
    QoreValue aot_init_expr{};       // preserved declaration initializer for AOT lowering
    uint64_t aot_init_order = 0;     // process-unique parse order for initializer ordering
    bool aot_init_self_storing = false; // initializer IR performs the global-variable store
    bool is_auto_type = false;          // true if declared type is an auto type
    bool no_narrowing = false;          // true if declared with auto! to disable type narrowing
    bool aot_import = false;            // true for AOT placeholders resolved by link/load context
    bool aot_init_done = false;         // declaration initializer has run for this storage
    bool raw_construct_decl = false;    // declared with raw constructor call syntax (our Cls x(...))
    bool pub;                           // is this global var public (valid and set for modules only)
    //! the flags that every write of the variable tests (VAR_FINALIZED, VAR_WATCHED), tested at once
    /** VAR_FINALIZED: the variable has already been cleared during Program destruction; set by the Program clearing
        its variables; a thread that ends finalizes its thread_local variables for itself only (see hasWriteFlags()):
        it set this flag, and so made the variable read-only in every other thread.

        VAR_WATCHED: a data breakpoint of a debugger watches the variable; a write then notes the writing thread, which
        compares the watches at its next debugger event (qore#5565; see design/debugger-data-breakpoints.md).

        Both bits are tested in one load by hasWriteFlags(), as the finalized flag alone was, and a write that finds
        either one set continues in getLValueFlagged(), which getLValueIntern() tail-calls, keeping nothing live
        after the call, so a write of a variable that is not watched runs the same instructions.  The flags are not
        atomic, as the finalized flag was not: the writes of a variable that is not thread_local test them with the
        variable's lock held, and the flags of such a variable are changed with its write lock held; a thread_local
        variable never gets VAR_WATCHED, as its writes take no lock: each thread compares its own value of a watched
        thread_local variable at each of its debugger events instead (see evalThreadValueIfAny()), and its finalized
        flag is set as before.
    */
    mutable uint8_t write_flags = 0;
    //! the kind of the variable (VK_THREAD_LOCAL, VK_PROCESS_INFO), tested at once by the reads (see eval())
    /** Set when the variable is created, before it can be reached by other threads, and never changed: a read tests
        it in the one load that tested whether the variable is thread_local
    */
    uint8_t var_kind;
    //! the key of the values of a thread_local variable in each thread; never reused, 0 if not thread_local
    /** The address of the variable is not a key: a variable of a Program created after another one was deleted can
        have the address of a deleted variable, and was given the value that the deleted variable had in the thread
    */
    uint64_t tl_serial = 0;
    //! the Program owning a thread_local variable, which it is parsed or loaded in, for identification only
    /** A thread that ends, or whose values are cleared between tasks, enters it to release its value, so that the
        Program can still run the value's destructors (see ThreadLocalVarRegistry in lib/thread.cpp); the Program can
        be deleted before the variable, which another Program can import

        Also the Program of a process-information variable (see VK_PROCESS_INFO), which is read only while the
        variable is not finalized, with the variable's lock held: the Program finalizes its variables before it is
        deleted (see processInfoWithheld())
    */
    const QoreProgram* tl_pgm = nullptr;
    //! the ID of tl_pgm, which identifies it: its address can be reused by a Program created after it was deleted
    qore_program_id_t tl_pgm_id = 0;
    //! the number of Programs' references that import this thread_local variable (Var(Var*, ...)), see clearLocal()
    /** Not the reference count, which other holders raise too (a data breakpoint, a comparison of one) at any time
    */
    std::atomic<unsigned> tl_importers{0};

    //! What a reference to a trusted module's public variable records about the import (qore#5664)
    struct ModuleVarImport {
        //! the Program whose namespace holds the reference: the importer
        /** The reference is one of the Program's global variables, so the Program outlives every write that its
            code makes through it; a reference that another Program holds to this one (see Var(Var*, ...)) is
            written through without reading this pointer (see getLValueIntern())
        */
        QoreProgram* importer;
        //! the name of the module that declares the variable
        std::string module_name;
        //! the namespace path of the variable in the importer, ex: \c "MyModule::value"
        std::string path;
    };
    //! Set on a reference to a public variable of a trusted module, or to such a reference, and never changed
    /** Set before the reference is published in its Program's namespace; a write through the reference is refused
        when the importer is sandboxed or restricted from controlling the process at the time of the write; see
        checkModuleVarWrite().  Reads never look at it.
    */
    std::unique_ptr<ModuleVarImport> module_import;
    //! the mortal declarations that the type of a variable imported from another Program names (refTypeDecls()), or
    //! nullptr (qore#7680)
    QoreTypeDeclRefs* type_decl_refs = nullptr;

    DLLLOCAL void del(ExceptionSink* xsink);

    //! Sets the serial and the owning Program of a thread_local variable
    DLLLOCAL void initThreadLocal() {
        if (threadLocal()) {
            tl_serial = qore_get_next_thread_local_var_serial();
            tl_pgm = qore_get_thread_local_var_owner(tl_pgm_id);
        }
    }

    //! Returns the lvalue of the variable; \a check_import is false for the target of a reference
    DLLLOCAL int getLValueIntern(LValueHelper& lvh, bool for_remove, bool check_import) const;
    //! Removes the variable's value; \a check_import is false for the target of a reference
    DLLLOCAL void removeIntern(LValueRemoveHelper& lvrh, bool check_import);
    //! Raises \c MODULE-VARIABLE-READ-ONLY and returns -1 if the importer may not write the module's variable
    DLLLOCAL int checkModuleVarWrite(ExceptionSink* xsink) const;
    //! Returns true if the code of the importer may not write the module's variable now
    DLLLOCAL bool moduleVarWriteRestricted() const;
    //! Returns true if this reference may not be written; see getLValueIntern()
    DLLLOCAL bool refWriteRefused(bool check_import) const;

    // not implemented
    Var(const Var&) = delete;

protected:
    bool builtin = false;

    DLLLOCAL ~Var() {
        aot_init_expr.discard(nullptr);
        delete parseTypeInfo;
        if (type_decl_refs) {
            qore_delete_type_decl_refs(type_decl_refs);
        }
    }

    //! the variable has been cleared during Program destruction (see write_flags)
    static constexpr uint8_t VAR_FINALIZED = (1 << 0);
    //! a data breakpoint watches the variable (see write_flags)
    static constexpr uint8_t VAR_WATCHED = (1 << 1);
    //! the variable is a process-information variable (see var_kind and VK_PROCESS_INFO): its writes are checked
    static constexpr uint8_t VAR_PROCESS_INFO = (1 << 2);

    //! the variable is thread_local (see var_kind)
    static constexpr uint8_t VK_THREAD_LOCAL = (1 << 0);
    //! the variable is one of the process-information variables of a Program (\c Qore::ARGV, \c Qore::QORE_ARGV,
    //! \c Qore::ENV; see var_kind)
    /** They are external information: code that may not read it (qore_runtime_withholds_external_info()) reads them
        as they are in a Program restricted from external information, and may not write them (qore#9153), unless they
        are the variables of its own Program restricted from external information, which hold only what was assigned
        to them there (see qore_process_info_var_withheld())
    */
    static constexpr uint8_t VK_PROCESS_INFO = (1 << 1);

    //! returns true if the variable is thread_local
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool threadLocal() const {
        return var_kind & VK_THREAD_LOCAL;
    }

    //! the read of a process-information variable (see VK_PROCESS_INFO)
    DLLLOCAL __attribute__((noinline, cold)) QoreValue evalProcessInfo() const;

    //! returns true if the running code may not be given the value of this process-information variable; the
    //! variable's lock must be held
    /** \a runtime_withheld is the result of qore_runtime_withholds_external_info(): it is not withheld if the running
        code may read external information, or if the variable is one of its Program's, which is restricted from
        external information and whose variables were emptied: they hold only what was assigned to them there (see
        qore_program_private_base::withholdProcessInfo())
    */
    DLLLOCAL bool processInfoWithheld(bool runtime_withheld) const {
        assert(isProcessInfo());
        return runtime_withheld
            && ((write_flags & VAR_FINALIZED) || !qore_process_info_program_holds_own_values(tl_pgm));
    }

    //! raises \c SANDBOX-ACCESS-ERROR for a write or an lvalue of a process-information variable that the running code
    //! may not read (see VK_PROCESS_INFO)
    DLLLOCAL __attribute__((noinline, cold)) void raiseProcessInfoAccessError(ExceptionSink* xsink) const;

    //! returns true if a write of the variable must take getLValueFlagged(): it is finalized or watched
    /** A thread_local variable is also finalized in a thread that is ending, for that thread only; one test of the
        flags covers finalization and data breakpoints (qore#5565)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool hasWriteFlags() const {
        return write_flags || (threadLocal() && thread_local_vars_finalizing());
    }

    //! the write of a variable for which hasWriteFlags() is true (qore#5565)
    /** Raises the exception of a finalized variable, or notes the write of a watched one and sets \a lvh to the
        value as getLValueIntern() does.  getLValueIntern() tail-calls it, so the flagged path keeps nothing live in
        the caller after the call, and the write of a variable that is neither finalized nor watched runs the
        instructions that it ran before data breakpoints: no register is saved for it in the caller's prologue

        @return 0 for OK, -1 if an exception was raised
    */
    /** @param check_process_info false for the internal writes of a process-information variable (see
        getProcessInfoLValue())
    */
    DLLLOCAL __attribute__((noinline, cold)) int getLValueFlagged(LValueHelper& lvh,
            QoreLValue<qore_gvar_ref_u>& val, bool check_process_info = true) const;

    QoreLValue<qore_gvar_ref_u>& getVal() const {
        if (threadLocal()) {
            QoreLValue<qore_gvar_ref_u>* lvar;
            bool is_new;
            get_thread_local_lvalue(tl_serial, tl_pgm, tl_pgm_id, lvar, is_new);
            if (is_new) {
                if (is_ref) {
                    lvar->set(QV_Ref);
                    lvar->v.setPtr(val.v.getPtr(), val.v.isReadOnly());
                } else if (typeInfo) {
                    lvar->set(typeInfo);
                }
            }
            return *lvar;
        }
        return const_cast<QoreLValue<qore_gvar_ref_u>&>(val);
    }

public:
    DLLLOCAL Var(const QoreProgramLocation* loc, const char* n_name, bool is_thread_local = false)
            : loc(loc), name(n_name), pub(false), var_kind(is_thread_local ? VK_THREAD_LOCAL : 0) {
        initThreadLocal();
    }

    DLLLOCAL Var(const QoreProgramLocation* loc, const char* n_name, QoreParseTypeInfo* n_parseTypeInfo,
            bool is_thread_local = false) : loc(loc), name(n_name), parseTypeInfo(n_parseTypeInfo),
            pub(false), var_kind(is_thread_local ? VK_THREAD_LOCAL : 0) {
        initThreadLocal();
    }

    DLLLOCAL Var(const QoreProgramLocation* loc, const char* n_name, const QoreTypeInfo* n_typeInfo,
            bool builtin = false, bool is_thread_local = false)
            : loc(loc), name(n_name), pub(false),
              var_kind(is_thread_local ? VK_THREAD_LOCAL : 0), builtin(builtin) {
        initThreadLocal();
        const QoreTypeInfo* base_ti;
        no_narrowing = isNoNarrowMarkerType(n_typeInfo, base_ti);
        typeInfo = base_ti;
        val.set(base_ti);
    }

    //! Used when importing variables from another QoreProgram container
    DLLLOCAL Var(Var* ref, bool ro = false, bool is_thread_local = false, const char* import_as = nullptr);

    //! References the mortal declarations that the type of a variable imported from another Program names, which are
    //! freed with that Program otherwise, while the code of this Program is parsed and type-checked with the type
    //! (qore#7680); all or nothing: throws std::bad_alloc with nothing referenced; called before the variable is
    //! published
    DLLLOCAL void refTypeDecls();

    DLLLOCAL const char* getName() const;

    DLLLOCAL const std::string& getNameStr() const {
        return name;
    }

    DLLLOCAL bool isBuiltin() const {
        return builtin;
    }

    DLLLOCAL bool isThreadLocal() const {
        return threadLocal();
    }

    DLLLOCAL bool isGlobal() const {
        return !threadLocal();
    }

    //! marks one of the process-information variables of a Program (see VK_PROCESS_INFO)
    /** Called when the Program creates the variable, before it can be reached by other threads
    */
    DLLLOCAL void setProcessInfo(const QoreProgram* pgm) {
        assert(!is_ref);
        assert(!threadLocal());
        assert(pgm);
        tl_pgm = pgm;
        var_kind |= VK_PROCESS_INFO;
        write_flags |= VAR_PROCESS_INFO;
    }

    //! returns true if the variable is one of the process-information variables of a Program (see VK_PROCESS_INFO)
    DLLLOCAL bool isProcessInfo() const {
        return var_kind & VK_PROCESS_INFO;
    }

    //! returns the lvalue of a process-information variable for an internal write of the Program, which the code
    //! running does not make (see VK_PROCESS_INFO)
    DLLLOCAL int getProcessInfoLValue(LValueHelper& lvh) const;

    //! sets or clears the flag of a variable watched by data breakpoints (qore#5565)
    /** Called for the variable that holds the value (not a reference to another one) by the registry of the watched
        variables, which counts the watches of each variable (see lib/QoreDataBreakpoint.cpp)
    */
    DLLLOCAL void setWatched(bool watched) const {
        assert(!is_ref);
        assert(!threadLocal());
        // the writes test the flags with the variable's lock held (see write_flags)
        QoreAutoVarRWWriteLocker al(rwl);
        if (watched) {
            write_flags |= VAR_WATCHED;
        } else {
            write_flags &= static_cast<uint8_t>(~VAR_WATCHED);
        }
    }

    //! returns the variable that holds the value: this one, or the one that it refers to (an imported variable)
    DLLLOCAL const Var* getStorage() const {
        return is_ref ? val.v.getPtr()->getStorage() : this;
    }

    //! references the variable
    DLLLOCAL void ref() const {
        QoreReferenceCounter::ROreference();
    }

    DLLLOCAL int getLValue(LValueHelper& lvh, bool for_remove) const;
    DLLLOCAL void remove(LValueRemoveHelper& lvrh);

    DLLLOCAL void clearLocal(ExceptionSink* xsink) {
        // a thread_local variable that no other Program imports is used by no thread when its Program clears it, so
        // the values of every thread are released, while the Program can still run their destructors; the values of
        // the other threads of an imported one are released when the last Program holding it releases it (del()); the
        // importers are counted, not the references: the reference of another holder (a data breakpoint added while
        // the Program leaves its debugger) must not keep the values of the threads past the Program (qore#5565)
        if (threadLocal() && !tl_importers.load(std::memory_order_acquire)) {
            write_flags |= VAR_FINALIZED;
            printd(5, "Var::clearLocal() clearing thread_local '%s' %p\n", name.c_str(), this);
            release_thread_local_var(tl_serial, xsink);
            return;
        }
        QoreLValue<qore_gvar_ref_u>& val = getVal();
        if (!is_ref) {
            ValueHolder h(xsink);
            QoreAutoVarRWWriteLocker al(rwl);
            write_flags |= VAR_FINALIZED;
            printd(5, "Var::clearLocal() clearing '%s' %p\n", name.c_str(), this);
            {
                h = val.removeValue(true);
            }
        }
#ifdef DEBUG
        else
            printd(5, "Var::clearLocal() skipping imported var '%s' %p\n", name.c_str(), this);
#endif
    }

    DLLLOCAL void setInitial(AbstractQoreNode* v) {
        QoreLValue<qore_gvar_ref_u>& val = getVal();
        assert(val.type == QV_Node);
        // try to set an optimized value type for the value holder if possible
        val.set(typeInfo);
        discard(val.assignInitial(v), nullptr);
    }

    DLLLOCAL void preserveAOTInitExpr(const QoreValue& expr, bool self_storing = false);

    DLLLOCAL bool hasAOTInitExpr() const {
        return !aot_init_expr.isNothing();
    }

    DLLLOCAL QoreValue getAOTInitExpr() const {
        return aot_init_expr;
    }

    DLLLOCAL uint64_t getAOTInitOrder() const {
        return aot_init_order;
    }

    DLLLOCAL bool isAOTInitSelfStoring() const {
        return aot_init_self_storing;
    }

    DLLLOCAL bool isAOTInitDone() const;
    DLLLOCAL void setAOTInitDone();

    DLLLOCAL const Var* parseGetVar() const;

    DLLLOCAL bool isImported() const;

    DLLLOCAL bool isAOTImport() const {
        return aot_import;
    }

    DLLLOCAL void setAOTImport() {
        assert(!builtin);
        aot_import = true;
    }

    DLLLOCAL void deref(ExceptionSink* xsink);

    //! Returns the reference count of the variable: each reference to it in another namespace holds one (for the
    //! fault-injection test of the copies of namespaces, qore#9051)
    DLLLOCAL int referenceCount() const {
        return reference_count();
    }

    DLLLOCAL QoreValue eval() const;

    //! the value of a variable that is neither thread_local nor a reference, with its lock held (see eval())
    DLLLOCAL QoreValue evalHeldValue() const {
        return evalHeldValue(val);
    }

    //! Returns the value that \a lv holds, or the target of the weak reference that it holds, for a caller that
    //! holds its lock; instantiated for the values of global variables and of the static variables of classes
    template <typename U>
    DLLLOCAL static QoreValue evalHeldValue(const QoreLValue<U>& lv);

    //! Returns the current thread's value of a thread_local variable that holds its value (not a reference to
    //! another variable), as eval() does, without giving the thread a value of it if it has none (qore#5565)
    /** Used by the data breakpoints of the debugger, which compare the value of each thread at its debugger events:
        a thread that has no value of the variable reads no value, which is the value that it would get
    */
    DLLLOCAL QoreValue evalThreadValueIfAny() const;

    //! for the check of a process-wide registration: the value as eval(); with \a no_wait, returns -1 and does not
    //! wait if the lock of the variable is held (by another thread, or by this one), as the thread then may hold the
    //! lock of an object that the holder of the variable's lock waits for (qore#6948)
    DLLLOCAL int evalForCheck(QoreValue& rv, bool no_wait) const;

    //! Returns true if a read through a reference to the variable can read it with referenceFastRead() (qore#8263)
    /** The variable is neither imported from another Program (its value is then that of the other Program's
        variable, read with that variable's lock) nor thread_local (its value is the thread's); both are fixed when
        the variable is created, so this can be read without the lock
    */
    DLLLOCAL bool referenceFastReadable() const {
        return !is_ref && !var_kind;
    }

    //! Reads the value of a global variable for a read through a reference to it, as eval() reads it (qore#8263)
    /** The variable must be referenceFastReadable(); it is read only if it holds neither a reference, which is
        followed in the context of the reference, nor a weak reference; the type of the value is read under the
        variable's read lock, as another thread can assign it

        @param rv takes a reference to the value if the variable was read, as eval() gives it

        @return true if the variable was read; false if it must be read with eval() in the context of the reference
        (nothing was read then)
    */
    DLLLOCAL bool referenceFastRead(QoreValue& rv) const;

    // Returns 1 for an assigned integer, 0 for NOTHING, and -1 when the
    // variable requires the general reference-aware evaluation path.
    DLLLOCAL int evalInt(int64& result) const;

    DLLLOCAL void doDoubleDeclarationError(const QoreProgramLocation* loc) {
        // make sure types are identical or throw an exception
        if (parseTypeInfo) {
            parse_error(*loc, "global variable '%s' previously declared with type '%s'", name.c_str(),
                QoreParseTypeInfo::getName(parseTypeInfo));
            assert(!typeInfo);
        }
        if (typeInfo) {
            parse_error(*loc, "global variable '%s' previously declared with type '%s'", name.c_str(),
                QoreTypeInfo::getName(typeInfo));
            assert(!parseTypeInfo);
        }
    }

    DLLLOCAL void checkAssignType(const QoreProgramLocation* loc, const QoreTypeInfo *n_typeInfo);

    DLLLOCAL int parseInit() {
        QoreLValue<qore_gvar_ref_u>& val = getVal();

        if (is_ref) {
            return 0;
        }

        int err = 0;

        if (parseTypeInfo) {
            typeInfo = QoreParseTypeInfo::resolveAndDelete(parseTypeInfo, loc, err);
            refTypeInfo = QoreTypeInfo::getReferenceTarget(typeInfo);
            parseTypeInfo = nullptr;

            val.set(typeInfo);
        }

        if (raw_construct_decl) {
            const QoreTypeInfo* resolved = qore_resolve_raw_construct_type(typeInfo);
            if (resolved != typeInfo) {
                typeInfo = resolved;
                refTypeInfo = QoreTypeInfo::getReferenceTarget(typeInfo);
                val.set(typeInfo);
            }
        }

        // Check if this is a no-narrow marker type (disables type narrowing)
        const QoreTypeInfo* base_ti;
        if (isNoNarrowMarkerType(typeInfo, base_ti)) {
            no_narrowing = true;
            typeInfo = base_ti;
            refTypeInfo = QoreTypeInfo::getReferenceTarget(typeInfo);
            val.set(typeInfo);
        }

        // Set is_auto_type flag based on the resolved typeInfo
        is_auto_type = isAutoTypeInfo(typeInfo);

        return err;
    }

    DLLLOCAL static bool isAutoTypeInfo(const QoreTypeInfo* ti);

    //! Helper to check if a type is a no-narrow marker type and get the base type
    DLLLOCAL static bool isNoNarrowMarkerType(const QoreTypeInfo* ti, const QoreTypeInfo*& base_ti);

    DLLLOCAL QoreParseTypeInfo* copyParseTypeInfo() const {
        return parseTypeInfo ? parseTypeInfo->copy() : nullptr;
    }

    DLLLOCAL const QoreTypeInfo* parseGetTypeInfoForInitialAssignment();

    DLLLOCAL const QoreTypeInfo* parseGetTypeInfo();

    DLLLOCAL const QoreTypeInfo* getTypeInfo() const;

    DLLLOCAL bool hasTypeInfo() const;

    //! returns true if the declared type is still to be resolved, so that getTypeInfo() cannot be called
    DLLLOCAL bool isTypeUnresolved() const {
        return parseTypeInfo;
    }

    DLLLOCAL bool isRef() const;

    // only called with a new object declaration expression (ie our <class> $x())
    DLLLOCAL const char* getClassName() const;

    DLLLOCAL void setRawConstructDecl() {
        raw_construct_decl = true;
    }

    DLLLOCAL bool isPublic() const {
        return pub;
    }

    //! Returns true if the variable is exported when the Program it belongs to is imported as a module
    /** Builtin global variables and references imported from another Program or module are not user-public exports.
    */
    DLLLOCAL bool isUserPublic() const {
        return pub && !builtin && !is_ref;
    }

    //! Returns the variable that this reference refers to directly
    DLLLOCAL Var* getRefTarget() const {
        assert(is_ref);
        return val.v.getPtr();
    }

#ifdef DEBUG
    //! Returns the variable's lock for fork tests (qore#10067)
    DLLLOCAL QoreVarRWLock& dbgGetRWLock() const {
        return rwl;
    }
#endif

    //! Returns true if this is a reference to a trusted module's public variable (or to such a reference)
    DLLLOCAL bool isTrustedModuleVarImport() const {
        return (bool)module_import;
    }

    //! Records that this reference imports a trusted module's public variable into \a importer (qore#5664)
    /** Must be called before the reference is published in the importer's namespace
        @param importer the Program whose namespace holds this reference
        @param module_name the name of the module that declares the variable, or nullptr if unknown
        @param ns_path the namespace path of the variable in the importer (\c "" or \c "::" for the root namespace)
    */
    DLLLOCAL void setTrustedModuleVarImport(QoreProgram* importer, const char* module_name, const std::string& ns_path);

    //! Raises \c MODULE-VARIABLE-READ-ONLY and returns -1 if the code of \a writer may not write the variable
    /** For code that writes for another Program, such as the reflection API (see QoreExternalGlobalVar::setValue()):
        the variable is a trusted module's if it is an import of a module's public variable or a variable of the
        Program of a trusted module (\a owner)
    */
    DLLLOCAL int checkModuleStateWriter(const QoreProgram* writer, const QoreProgram* owner, ExceptionSink* xsink) const;

    //! Records that this reference imports into \a importer the same module variable as \a src
    DLLLOCAL void setTrustedModuleVarImport(QoreProgram* importer, const Var& src, const std::string& ns_path) {
        assert(src.module_import);
        setTrustedModuleVarImport(importer, src.module_import->module_name.c_str(), ns_path);
    }

    DLLLOCAL void setPublic() {
        assert(!pub);
        pub = true;
    }

    DLLLOCAL const QoreProgramLocation* getParseLocation() const {
        return loc;
    }

    DLLLOCAL bool isAutoType() const {
        return is_auto_type;
    }

    DLLLOCAL bool isNoNarrowing() const {
        return no_narrowing;
    }

    DLLLOCAL void setNoNarrowing() {
        no_narrowing = true;
    }

    //! Returns the module name that defined this variable, or nullptr if not set
    DLLLOCAL const char* getModuleName() const {
        return from_module.empty() ? nullptr : from_module.c_str();
    }

    //! Assigns the current module context to this variable
    DLLLOCAL void assignModule();

private:
    QORE_DEBUG_LIVE_COUNTER(QDLT_VAR);
};

DLLLOCAL void delete_global_variables();

//! returns the value that the process-information variable \a v has in a Program restricted from external
//! information: an empty hash for \c ENV and an empty list for \c ARGV and \c QORE_ARGV
DLLLOCAL QoreValue qore_get_restricted_process_info_value(const Var* v);

DLLLOCAL extern QoreHashNode* ENV;

//typedef std::set<const void*> lvid_set_t;
typedef vector_set_t<const void*> lvid_set_t;

// track obj count changes
struct ObjCountRec {
    // container
    const AbstractQoreNode* con;
    // initial count (true = possible recursive cycle, false = no cycle possible)
    bool before;
    // true if the container was reached through a weak reference, which does not count for the container that holds
    // it: the change of its count is not written to the entry before it, which can even be the container itself
    // (qore#7321); a path resolved for delete or remove does not retype it, as it is shared
    bool shared = false;
    // set by LValueHelper::writeWeakPathChanges() once the change of the container was written to its holder
    bool edge_written = false;
    // the following members are set only when the path is resolved for delete or remove (see
    // LValueHelper::pushPathContainer()), except declared_members for an object, which is always set (qore#6435)
    // true if the types of the container's members are declared: an object or a hashdecl hash
    bool declared_members;
    // the declared type of the lvalue holding the container
    const QoreTypeInfo* holder_type;
    // the declared type of a reference naming the container, if any
    const QoreTypeInfo* ref_type;
#ifdef DEBUG
    // true if the members above were set (the path was resolved for delete or remove)
    bool path_info = false;
#endif

    DLLLOCAL ObjCountRec(const QoreListNode* c);
    DLLLOCAL ObjCountRec(const QoreHashNode* c);
    DLLLOCAL ObjCountRec(const QoreObject* c);
    DLLLOCAL int getDifference();
};

//! The current thread's spare block for one ObjCountRec (#5578): see ObjCountRecAllocator
/** nullptr: no block; QORE_OBJCOUNT_REC_BLOCK_CLOSED: the thread's data was deleted, no block is kept any more;
    any other value: the block
*/
DLLLOCAL extern constinit thread_local void* qore_objcount_rec_block;

//! The value of qore_objcount_rec_block after the thread's data was deleted (not a block: blocks are aligned)
#define QORE_OBJCOUNT_REC_BLOCK_CLOSED (reinterpret_cast<void*>(uintptr_t(1)))

//! Frees the current thread's spare ObjCountRec block and keeps none after it (when the thread's data is deleted)
/** An lvalue operation that runs in the thread later (ex: in a thread_local destructor) then releases its block
    instead of keeping it in the slot, where nothing would free it when the thread ends
*/
DLLLOCAL void qore_free_objcount_rec_block();

//! Keeps the current thread's spare ObjCountRec block again (when the thread's data is created)
DLLLOCAL void qore_open_objcount_rec_block();

#ifdef DEBUG
//! Debug-only: the record of \a l allocated and released as an lvalue path's; returns true if the thread keeps it
DLLLOCAL bool qore_dbg_objcount_rec_release(const QoreListNode* l);
#endif

//! The allocator of the object-count records of an lvalue path, which keeps one block for one record per thread
/** Most lvalue paths have one container (a list, a hash or an object holding the lvalue), whose record took an
    allocation and a release of its own for each lvalue operation; the block of a single record is now kept for the
    thread's next path instead (#5578).  Unlike a record stored in LValueHelper itself, this leaves the size of
    LValueHelper, and so the frames of the functions that hold one (QoreIRInterpreter::execute()), unchanged.
*/
template <typename T>
class ObjCountRecAllocator {
    // the spare block has the size of one ObjCountRec: no other type may use the allocator (ex: by a rebind)
    static_assert(std::is_same_v<T, ObjCountRec>, "ObjCountRecAllocator allocates ObjCountRec only");

public:
    typedef T value_type;

    DLLLOCAL ObjCountRecAllocator() noexcept = default;

    template <typename U>
    DLLLOCAL ObjCountRecAllocator(const ObjCountRecAllocator<U>&) noexcept {
    }

    DLLLOCAL T* allocate(size_t n) {
        // a block, not nullptr or QORE_OBJCOUNT_REC_BLOCK_CLOSED
        if (n == 1 && reinterpret_cast<uintptr_t>(qore_objcount_rec_block) > 1) {
            void* p = qore_objcount_rec_block;
            qore_objcount_rec_block = nullptr;
            return static_cast<T*>(p);
        }
        return std::allocator<T>().allocate(n);
    }

    DLLLOCAL void deallocate(T* p, size_t n) noexcept {
        // kept only in an empty slot: a closed slot releases it
        if (n == 1 && !qore_objcount_rec_block) {
            qore_objcount_rec_block = p;
            return;
        }
        std::allocator<T>().deallocate(p, n);
    }

    template <typename U>
    DLLLOCAL bool operator==(const ObjCountRecAllocator<U>&) const noexcept {
        return true;
    }

    template <typename U>
    DLLLOCAL bool operator!=(const ObjCountRecAllocator<U>&) const noexcept {
        return false;
    }
};

typedef std::vector<ObjCountRec, ObjCountRecAllocator<ObjCountRec>> ocvec_t;

#ifdef DEBUG
//! returns the number of recursive-reference scans started by lvalue operations in the current thread
/** for tests; see dbg_get_lvalue_scan_count()
*/
DLLLOCAL int64 q_get_lvalue_scan_count();
//! returns the number of values examined while collecting objects held by removals in this thread
DLLLOCAL int64 q_get_lvalue_removal_visit_count();
//! returns the number of object identity comparisons made by removal bookkeeping in this thread
DLLLOCAL int64 q_get_lvalue_removal_probe_count();
//! records one object identity comparison by removal bookkeeping
DLLLOCAL void q_record_lvalue_removal_probe();
//! returns the number of lazy removal-tracker states allocated in this thread
DLLLOCAL int64 q_get_lvalue_removal_allocation_count();
//! returns the number of old values of number lvalues copied by post-increments and post-decrements in this thread
/** for tests; see dbg_get_number_old_value_copy_count()
*/
DLLLOCAL int64 q_get_number_old_value_copy_count();
#endif

//! Identities held by a removal until its recursive-reference scan completes
/** The first two objects are stored inline.  Larger object sets and nested-container visitation use lazy storage, so
    an ordinary lvalue has the same storage as the old vector and removing a flat value with up to two objects allocates nothing.
    These pointers borrow the removed values' lifetime; no reference is released by this tracker.
*/
class QoreRemovedValueTracker {
public:
    DLLLOCAL QoreRemovedValueTracker() = default;
    DLLLOCAL QoreRemovedValueTracker(QoreRemovedValueTracker&& other) noexcept
            : first(other.first), second(other.second), state(other.state) {
        other.first = other.second = nullptr;
        other.state = nullptr;
    }
    DLLLOCAL ~QoreRemovedValueTracker() {
        if (state) {
            releaseState();
        }
    }
    DLLLOCAL bool empty() const { return !first; }
    DLLLOCAL void add(const RObject* obj);
    DLLLOCAL bool contains(const RObject* obj) const;
    DLLLOCAL bool visit(const AbstractQoreNode* container);
    DLLLOCAL bool tracking() const { return state; }

    //! Calls \a f with each object tracked (#6335)
    /** \a f may scan the objects, which can add to the tracker: the inline objects are read before each call, and the
        objects of the lazy table are copied first.  The tracker borrows the identities of live objects; the scan needs
        them as mutable objects.
    */
    template <typename F>
    DLLLOCAL void forEach(F f) const {
        RObject* a = const_cast<RObject*>(first);
        RObject* b = const_cast<RObject*>(second);
        if (state) {
            std::vector<RObject*> more;
            collectState(more);
            if (a) f(a);
            if (b) f(b);
            for (RObject* o : more) f(o);
            return;
        }
        if (a) f(a);
        if (b) f(b);
    }

private:
    struct ObjectEqual;
    struct State;
    const RObject* first = nullptr;
    const RObject* second = nullptr;
    State* state = nullptr;

    DLLLOCAL void releaseState();
    DLLLOCAL State& getState();
    DLLLOCAL void collectState(std::vector<RObject*>& out) const;
    DLLLOCAL QoreRemovedValueTracker(const QoreRemovedValueTracker&) = delete;
    DLLLOCAL QoreRemovedValueTracker& operator=(const QoreRemovedValueTracker&) = delete;
};
static_assert(sizeof(QoreRemovedValueTracker) == sizeof(std::vector<const RObject*>),
    "removal bookkeeping must not grow ordinary lvalue frames");

// this class grabs global variable or object locks for the duration of the scope of the object
// no evaluations can be done while this object is in scope or a deadlock may result
//! The Programs of the references that an lvalue was reached through, entered until the lvalue has been used
/** Each Program was entered with a thread count, which release() leaves (qore_program_private::decThreadCount()):
    the LValueHelper's destructor, and its constructors when they throw, call it; the class has no destructor of its
    own, so that an lvalue reached through no reference to another Program costs only the test in release().  An entry
    that add() cannot store is left before the exception is passed on.
*/
class QoreLValueReferencePrograms {
public:
    DLLLOCAL QoreLValueReferencePrograms() = default;

    DLLLOCAL QoreLValueReferencePrograms(QoreLValueReferencePrograms&& o) {
        if (o.first) {
            first = o.first;
            more = o.more;
            tid = o.tid;
            o.first = nullptr;
        }
    }

    DLLLOCAL ~QoreLValueReferencePrograms() {
        // the owner has left the Programs
        assert(!first);
    }

    QoreLValueReferencePrograms(const QoreLValueReferencePrograms&) = delete;
    QoreLValueReferencePrograms& operator=(const QoreLValueReferencePrograms&) = delete;

    //! Adds a Program entered, which is left if it cannot be stored (std::bad_alloc)
    /** @param e the entry; all entries are the current thread's
    */
    DLLLOCAL void add(const QoreReferenceProgramEntry& e) {
        assert(e.pgm);
        if (!first) {
            first = e.pgm;
            more = nullptr;
            tid = e.tid;
            return;
        }
        assert(tid == e.tid);
        addMore(e.pgm);
    }

    //! Leaves the Programs
    /** @param xsink for the exceptions of clearing a Program deleted while the thread was in it, or nullptr to handle
        them here
    */
    DLLLOCAL void release(ExceptionSink* xsink) {
        // a lvalue reached through no reference to another Program, the usual case, costs only this test
        if (first) {
            releaseIntern(xsink);
        }
    }

private:
    //! the first Program; a chain of references through other Programs adds the others to \a more
    QoreProgram* first = nullptr;
    //! set, and read, only if \a first is set
    std::vector<QoreProgram*>* more;
    //! the TID of the thread that entered the Programs; set, and read, only if \a first is set
    int tid;

    //! adds a Program after the first one; see add()
    DLLLOCAL void addMore(QoreProgram* p);

    //! leaves the Programs; \a first is set
    DLLLOCAL void releaseIntern(ExceptionSink* xsink);
};

//! the source of a weak assignment read as an rvalue reads it, from the first step of its path that an lvalue cannot
//! take (qore#7351)
/** A slice, a member that the object gives through memberGate() or an accessor or that is not declared public, an index
    of a value that is not a list or a hash: the lvalue stops there, and the value it reached and the steps left, with
    their evaluated keys and indexes, are read as the operators read them after the lvalue is released, as
    memberGate() and the accessors run Qore code.  The keys are not evaluated again.
*/
class WeakSourceRead {
public:
    DLLLOCAL WeakSourceRead() = default;

    //! takes the reference of \a v, the value of the path where the lvalue stopped
    DLLLOCAL void setValue(QoreValue v) {
        assert(!value.hasNode());
        value = v;
    }

    //! releases the values that read() did not take
    DLLLOCAL ~WeakSourceRead();

    //! adds a step, with a reference of its own to \a key; a member or key step (\a member) or an index step with the
    //! string_index_char and negative_offsets of its operator
    DLLLOCAL void addStep(const QoreValue& key, bool member, bool string_index_char, bool negative_offsets);

    //! returns the value of the path read from the value where the lvalue stopped; the caller owns the reference
    /** in the Program \a pgm, from which the plugins of an index step are dispatched; the values are released
    */
    DLLLOCAL QoreValue read(QoreProgram* pgm, ExceptionSink* xsink);

    //! releases the values
    DLLLOCAL void clear(ExceptionSink* xsink);

private:
    struct Step {
        //! the evaluated key or index, with a reference
        QoreValue key;
        //! true for a member or key step, false for an index step
        bool member;
        bool string_index_char;
        bool negative_offsets;
    };

    //! the value of the path read so far, with a reference
    QoreValue value;
    //! the steps left, from the step where the lvalue stopped to the last one
    std::vector<Step> steps;
};

class QoreRegisteredMarkWalk;
struct ClosureVarValue;

//! Referenced objects to mark as registered, released when it is destroyed (qore#7882)
struct QoreRegisteredObjectList {
    std::vector<QoreObject*> objects;
    //! the variables that the closures of the value captured, referenced, to mark as registered with the objects
    //! (qore#7937)
    std::vector<ClosureVarValue*> cells;

    DLLLOCAL QoreRegisteredObjectList() = default;
    DLLLOCAL QoreRegisteredObjectList(const QoreRegisteredObjectList&) = delete;
    DLLLOCAL QoreRegisteredObjectList& operator=(const QoreRegisteredObjectList&) = delete;

    DLLLOCAL ~QoreRegisteredObjectList() {
        release(nullptr);
    }

    //! Marks the objects that are not registered yet as registered with their contents still to be read
    //! (WG_REGISTERED_PENDING), each under the lock of the entry of its pin table, which the stores of builtin methods
    //! take to test the mark (qore_registered_store_mark(); qore#9569), and the captured variables as registered;
    //! returns 0, or the code of qore_registration_raise() for an object that could not be marked, with \a desc set
    //! (the objects marked before it stay marked)
    DLLLOCAL int markPending(std::string* desc);

    //! Marks the objects as registered and done (clears WG_REGISTERED_PENDING); takes no lock (for objects whose
    //! graphs a walk has read in full and accepted)
    DLLLOCAL void markDone();

    //! Releases the objects; the exceptions of their destructors go to \a xsink, or are discarded if it is nullptr
    DLLLOCAL void release(ExceptionSink* xsink);
};

//! The values that an lvalue helper releases after its locks (LValueHelper::tvec, qore#8081)
/** A vector of node pointers in two words instead of std::vector's three, so that the helper, which is in the frame of
    each function that uses one (QoreIRInterpreter::execute() among them, which every level of a recursion of
    interpreted code puts on the stack), is no larger for the values that it keeps when memory runs out.  Growth raises
    std::bad_alloc, as std::vector's does.
*/
class LValueTempVec {
public:
    typedef AbstractQoreNode** iterator;
    typedef AbstractQoreNode* const* const_iterator;

    DLLLOCAL LValueTempVec() noexcept = default;

    DLLLOCAL LValueTempVec(LValueTempVec&& o) noexcept : data(o.data), count(o.count), cap(o.cap) {
        o.data = nullptr;
        o.count = 0;
        o.cap = 0;
    }

    LValueTempVec(const LValueTempVec&) = delete;
    LValueTempVec& operator=(const LValueTempVec&) = delete;

    //! no call when there is no storage, as with std::vector: most helpers save nothing
    DLLLOCAL ~LValueTempVec() {
        if (data) {
            ::operator delete(data);
        }
    }

    DLLLOCAL size_t size() const {
        return count;
    }

    DLLLOCAL size_t capacity() const {
        return cap;
    }

    DLLLOCAL bool empty() const {
        return !count;
    }

    DLLLOCAL iterator begin() {
        return data;
    }

    DLLLOCAL iterator end() {
        return data + count;
    }

    DLLLOCAL const_iterator begin() const {
        return data;
    }

    DLLLOCAL const_iterator end() const {
        return data + count;
    }

    DLLLOCAL AbstractQoreNode*& operator[](size_t i) {
        assert(i < count);
        return data[i];
    }

    DLLLOCAL AbstractQoreNode* operator[](size_t i) const {
        assert(i < count);
        return data[i];
    }

    //! adds \a n; std::bad_alloc if the vector is full and cannot grow, with nothing changed
    DLLLOCAL void push_back(AbstractQoreNode* n) {
        if (count == cap) [[unlikely]] {
            grow(count + 1);
        }
        data[count++] = n;
    }

    //! makes room for \a n values in all; std::bad_alloc if it cannot, with nothing changed
    DLLLOCAL void reserve(size_t n) {
        if (n > cap) {
            resize(n);
        }
    }

    //! inserts \a n before \a pos; std::bad_alloc if the vector is full and cannot grow, with nothing changed
    DLLLOCAL iterator insert(iterator pos, AbstractQoreNode* n) {
        size_t i = pos - data;
        assert(i <= count);
        if (count == cap) [[unlikely]] {
            grow(count + 1);
        }
        memmove(data + i + 1, data + i, (count - i) * sizeof(AbstractQoreNode*));
        data[i] = n;
        ++count;
        return data + i;
    }

    //! removes the value at \a pos
    DLLLOCAL iterator erase(iterator pos) {
        assert(pos >= data && pos < data + count);
        memmove(pos, pos + 1, (data + count - pos - 1) * sizeof(AbstractQoreNode*));
        --count;
        return pos;
    }

private:
    AbstractQoreNode** data = nullptr;
    uint32_t count = 0;
    uint32_t cap = 0;

    //! grows to at least \a n values, doubling the capacity as std::vector does; out of line
    DLLLOCAL void grow(size_t n);
    //! grows to exactly \a n values; std::bad_alloc if it cannot; out of line
    DLLLOCAL void resize(size_t n);
};

class LValueHelper final {
    friend struct qore_type_safe_ref_helper_priv_t;
    friend class LValueRemoveHelper;
    friend class LValueLockHandoffHelper;

private:
    // not implemented
    DLLLOCAL LValueHelper(const LValueHelper&) = delete;
    DLLLOCAL LValueHelper& operator=(const LValueHelper&) = delete;

protected:
    DLLLOCAL void assignNodeIntern(AbstractQoreNode* n) {
        //printd(5, "LValueHelper::assignNodeIntern() this: %p n: %p '%s'\n", this, n, get_type_name(n));

        assert(val || qv);
        if (val) {
            val->assign(n);
        } else {
            *qv = n;
        }
    }

    //! Replaces the enum value \a current that the lvalue holds with an owned copy of its base value
    /** see qore_enum_value_copy_for_write(); the lvalue's reference to the enum member is released here (releasing
        it executes no Qore code)

        @param current the enum value that the lvalue holds
        @param desc the description of the operation that modifies the copy in place, or nullptr; see ensureUnique()

        @return -1 if the lvalue's type refuses the copy and an exception was raised (only with \a desc), 0 if not
    */
    DLLLOCAL int replaceEnumForWrite(const QoreValue& current, const char* desc);

    //! ensureUnique() and ensureUnique(const char*): \a desc is used only if \a Checked
    template <bool Checked>
    DLLLOCAL int ensureUniqueImpl(const char* desc) {
        // a write-protected variable's container is only read (see setReadOnlyResolution()), as is one on the path of
        // a reference whose value is read, and the container of the lvalue's weak reference is changed as it is,
        // shared (see viewWeakContainer()); the flags are bits of one byte, tested at once
        if (read_only_resolution | read_value_only | weak_target_view) {
            return 0;
        }
        member_lvalue_modified = true;
        // an enum (QV_Enum, which QoreLValue::getValue() returns borrowed), a container or a string: never a scalar
        // that the lvalue stores natively in a node that getValue() would create and keep (qore#6094)
        QoreValue current = val ? val->getValue() : *qv;
        // an enum value, a short string held inline and an opaque reference take the slow path
        if (!current.isPlainPointer()) [[unlikely]] {
            return ensureUniqueSlow(current, Checked ? desc : nullptr);
        }
        assert(!val || !val->optimized());
        ensureUniqueNode();
        return 0;
    }

    //! ensureUnique() for a value other than an ordinary node pointer: an enum value, an inline short string or an
    //! opaque reference; returns -1 if the copy of an enum value is refused (only with \a desc, see
    //! ensureUnique(const char*))
    DLLLOCAL QORE_INTERN_NOINLINE int ensureUniqueSlow(const QoreValue& current, const char* desc);

    //! ensureUnique() for a node held as an ordinary pointer or through an opaque reference
    DLLLOCAL void ensureUniqueNode() {
        AbstractQoreNode* current_value = getNodeValue();
        assert(current_value && current_value->getType() != NT_OBJECT);

        if (current_value->is_unique()) {
            return;
        }
        // the references that the helper itself holds to a container that it reached through a weak reference
        // earlier on its path do not make the container shared: a copy would leave the weak references on the
        // original, which the helper then releases (qore#7352).  The lvalue holds the container now, so the helper
        // releases them, and the container is unique
        if ((cold_flags & ColdHoldsWeakLocks) && releaseOwnWeakLocks(current_value)) [[unlikely]] {
            assert(current_value->is_unique());
            return;
        }
        // the copy, out of line, so that the inline check stays small (qore#8081)
        copyOnWriteNode(current_value);
    }

    //! Replaces the shared node that the lvalue holds with a copy and saves the node for release after the locks
    /** Room for the save is made first, so that a failure changes nothing (qore#8081)

        @param hold the count of the weak references of the node that a weak assignment from the lvalue holds, or
        nullptr: the count of the copy is taken before the copy is stored in the lvalue, and it replaces the count
        of the node after (qore#9615)
    */
    DLLLOCAL QORE_INTERN_NOINLINE void copyOnWriteNode(AbstractQoreNode* current_value,
            QoreWeakSourceHold* hold = nullptr);

    //! if the only references to \a n other than that of the lvalue holding it are the ones that the helper holds
    //! in its temporaries (the references it took as it locked \a n at weak steps of its path, or the original that
    //! a copy-on-write step of the path replaced), releases them and returns true (qore#7352)
    /** The lvalue holds \a n, under its lock, so \a n is not freed; nothing is allocated and nothing throws
    */
    DLLLOCAL QORE_INTERN_NOINLINE bool releaseOwnWeakLocks(AbstractQoreNode* n);

    DLLLOCAL int doListLValue(const QoreSquareBracketsOperatorNode* op, bool for_remove);
    //! doListLValue() for the source of a weak assignment (\a WeakSource) or any other path (qore#7351)
    template <bool WeakSource>
    DLLLOCAL int doListLValueImpl(const QoreSquareBracketsOperatorNode* op, bool for_remove);
    //! raises the exception of a negative index of a list or a buffer and returns -1; returns -1 without an exception
    //! for the source of a weak assignment (see weak_source_resolution)
    DLLLOCAL int raiseNegativeIndex(const QoreSquareBracketsOperatorNode* op, int64 ind);
    //! checks the stack and records the lvalue ID of a reference that is resolved; nullptr if the stack is exhausted
    DLLLOCAL const lvalue_ref* startReferenceLValue(const ReferenceNode* ref);
    DLLLOCAL int doListLValue(const QoreSquareBracketsOperatorNode* op, RuntimeConfig& rc, bool for_remove);
    template <bool WeakSource>
    DLLLOCAL int doListLValueImpl(const QoreSquareBracketsOperatorNode* op, RuntimeConfig& rc, bool for_remove);
    DLLLOCAL int setBufferElementLValue(QoreBufferNode* b, size_t index);
public:
    //! binds the lvalue to a temporary holding a static variable's value read from external storage
    /** the value is written back through the variable's accessor when this object is destroyed
    */
    DLLLOCAL int setStaticVarAccessorLValue(QoreVarInfo& vi);
    //! Binds an external member to a temporary; writes are committed after releasing lvalue locks
    /** @param object the object
        @param member the member name
        @param accessor_info the declaration of a member held in external storage with accessors, or nullptr for an
        undeclared member handled by the class's write gate
    */
    DLLLOCAL int setMemberWriteGateLValue(QoreObject* object, const char* member,
            const QoreMemberInfo* accessor_info = nullptr);
    // An object reached through an external member has its own identity; mutating it does not replace
    // the parent's reference. Keep the temporary alive, but stop writing it back to the parent.
    DLLLOCAL void disableMemberWriteBack() {
        if (member_lvalue) {
            member_lvalue->write_back = false;
        }
    }
    DLLLOCAL bool isMemberWriteGateLValue() const {
        return member_lvalue && qv == &*member_lvalue->value && !member_lvalue->static_var;
    }
protected:
    DLLLOCAL int doHashLValue(qore_type_t t, const char* mem, bool for_remove);
    DLLLOCAL int doObjLValue(QoreObject* o, const char* mem, bool for_remove);
    DLLLOCAL int doObjLValue(QoreObject* o, const char* mem, bool for_remove, const qore_class_private* class_ctx);
    DLLLOCAL int doHashObjLValue(const QoreHashObjectDereferenceOperatorNode* op, bool for_remove);
    //! doHashObjLValue() for the source of a weak assignment (\a WeakSource) or any other path (qore#7351)
    template <bool WeakSource>
    DLLLOCAL int doHashObjLValueImpl(const QoreHashObjectDereferenceOperatorNode* op, bool for_remove);
    DLLLOCAL int doHashObjLValue(const QoreHashObjectDereferenceOperatorNode* op, RuntimeConfig& rc, bool for_remove);
    template <bool WeakSource>
    DLLLOCAL int doHashObjLValueImpl(const QoreHashObjectDereferenceOperatorNode* op, RuntimeConfig& rc,
            bool for_remove);
    //! the root of the lvalue of a background expression, or an error for another value that is not an lvalue
    //! (issue #5723); out of line, so that doLValue() stays as small as before for the lvalues of other expressions
    DLLLOCAL __attribute__((noinline, cold)) int doBackgroundRootLValue(const QoreValue& n);

    DLLLOCAL int makeIntQv(const char* desc);

    //! returns true if the lvalue's type does not hold an integer but takes one with a conversion
    /** an integer result of an operation is then stored as an integer assigned to the lvalue would be, converted to
        the lvalue's type, so that a typed lvalue always holds a value of its declared type (ex: \c float,
        \c softfloat or \c softstring)
    */
    DLLLOCAL bool intResultNeedsConversion() const;

    //! stores an integer result of an operation, converted to the lvalue's type; returns the integer result
    DLLLOCAL int64 storeIntResult(int64 newVal, const char* desc);

    //! returns true if the lvalue's type does not hold a float but takes one with a conversion (ex: number)
    DLLLOCAL bool floatResultNeedsConversion() const;

    //! stores a float result of an operation, converted to the lvalue's type; returns the float result
    DLLLOCAL double storeFloatResult(double newVal, const char* desc);

    //! returns true if the lvalue's type does not hold a number but takes one with a conversion (ex: softint)
    DLLLOCAL bool numberResultNeedsConversion() const;

    //! stores a number result of an operation, converted to the lvalue's type; takes the reference of \a n
    /** @return 0 for OK, -1 if the lvalue's type refused the result (an exception was raised)
    */
    DLLLOCAL int storeNumberResult(QoreNumberNode* n, const char* desc);
    DLLLOCAL int makeIntVal(const char* desc);

    //! returns true if a removal started with startContainerRemoval() left the reachable objects unchanged
    DLLLOCAL bool removalKeptGraph() const;

    DLLLOCAL int makeFloat(const char* desc);
    DLLLOCAL int makeNumber(const char* desc);

    //! returns the value of the lvalue; see getValue() const
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue getValueIntern() const {
        assert(!weak_object_view || (!val && qv == &weak_view));
        if (!val) {
            return *qv;
        }
        QoreValue rv = val->getValue();
        // only a natively stored scalar can be returned in a new node; a node or an inline value is the lvalue's
        if (val->optimized() && rv.isPointer()) {
            keepCreatedNode(rv);
        }
        return rv;
    }

    //! keeps the node that getValue() created for a natively stored scalar in tvec
    DLLLOCAL QORE_INTERN_NOINLINE void keepCreatedNode(QoreValue rv) const;

    DLLLOCAL int doRecursiveException() {
        vl.xsink->raiseException("REFERENCE-ERROR", "recursive reference detected in assignment");
        return -1;
    }

public:
    AutoVLock vl;

private:
    typedef LValueTempVec nvec_t;
    //! values released when the helper is destroyed, after the locks; getValue() adds the nodes that it creates
    mutable nvec_t tvec;
    //! values that the helper owns and could not save in tvec for lack of memory (saveTemp()), and those that an
    //! assignment still held when it failed for lack of memory (keepFailedInput()), released after the locks as the
    //! values of tvec are; set only when the operation fails with std::bad_alloc: the value of the save that failed or
    //! the value of the assignment, and the source of a weak or opaque assignment (qore#8081)
    //! (valid only with ColdPendingRelease: the normal path neither initializes nor reads it)
    AbstractQoreNode* pending_release[2];
    //! the values of a merge's SafeDerefHelper that could not be saved in tvec for lack of memory, taken over without
    //! an allocation and released after the locks (adoptPendingValues(), qore#8081)
    arg_vec_t* pending_values;
    lvid_set_t* lvid_set = nullptr;
    //! the Programs of the references that the lvalue was reached through, entered until the lvalue has been used
    /** see keepReferenceProgram() and adoptReferenceProgram()
    */
    QoreLValueReferencePrograms ref_pgms;
    // to track object count changes
    ocvec_t ocvec;
public:
    //! how a helper made with ReadAccess resolves the lvalue
    enum read_access_e : uint8_t {
        //! for writing: the default
        RA_NONE = 0,
        //! only to read the variable that a reference names directly
        RA_VAR = 1,
        //! only to read an element or member of a variable that a reference names
        RA_ELEMENT = 2,
    };
private:
    // the small members, together, in four words (qore#8081): a helper is in the frame of each function that uses
    // one, such as QoreIRInterpreter::execute(), which every level of a recursion of interpreted code puts on the
    // stack
    // recursive delta: change to recursive reference count; first, so that it and removal_scan_count take a word
    // and the one byte members that follow take the next one, so that the helper, which the frames of the
    // interpreters hold, is no larger
    int rdt = 0;
    //! the scan count of a list or hash in \a removal_container when the removal started; next to rdt
    unsigned removal_scan_count = 0;
    //! the bits above; 0 on the normal path, where the destructor tests the bits of its work with one instruction, as
    //! it tests the flag of develop's weak locks; two bytes since qore#8936 (the bits of the first byte are all in use)
    uint16_t cold_flags = 0;
    //! the number of the entries at the start of tvec that hold the helper's own locks of the lists and hashes of
    //! weak references (holdWeakLock()), which scanWeakContainerRemovals() does not walk; saturates (qore#7373)
    uint8_t weak_lock_count = 0;
    //! set while the helper only reads the lvalue that a reference names (see ReadAccess)
    /** A read-only import, such as a sandboxed Program's import of a trusted module's public variable, can then be
        read through a reference.  Resolving an element or member of such a variable could change it (it can create
        a missing hash key or copy a shared container), so its containers are then resolved without being changed
        (see setReadOnlyResolution())
    */
    read_access_e read_access = RA_NONE;
    // the following flags are bits of one byte: they are initialized together, and ensureUniqueImpl() tests three of
    // them at once (see the #7297 follow-up)
    //! set while the containers of a write-protected variable are resolved to read an element; see
    //! setReadOnlyResolution()
    bool read_only_resolution : 1 = false;
    //! set when the value of a reference is only read (ReadAccess): the containers on the whole path, also past an
    //! object, are resolved without being changed (qore#6435)
    bool read_value_only : 1 = false;
    //! the helper designates the container of the lvalue's weak reference (see viewWeakContainer())
    bool weak_target_view : 1 = false;
    //! the lvalue's storage is not changed and is not read again (see leaveUnchangedLValue())
    bool unchanged_lvalue : 1 = false;
    //! the operation on the unchanged lvalue added or removed a value that needs a scan (see changedScannedValue())
    bool unchanged_lvalue_scan : 1 = false;
    //! set when the source of a weak assignment is resolved to make its container unique (WeakSourceAccess,
    //! setWeakSourceResolution()): an element that does not exist (also an index beyond the start of a list) is no
    //! lvalue, without an exception, as an rvalue read of it gives no value (qore#7242)
    bool weak_source_resolution : 1 = false;
    //! set when the source of the weak assignment is a weak reference that code that a sandbox governs made: the one
    //! that is stored is made from it (see lockWeakAssignmentSource(), qore#9599); kept for the retries of the store
    bool weak_source_sandbox_made : 1 = false;
    //! set when the lvalue rejected the value an operation converted for it; see ~LValueHelper()
    bool write_rejected : 1 = false;
    //! set when a member lvalue with a write-back was changed
    bool member_lvalue_modified : 1 = false;
    // the flags that follow are the bits of the next bytes, after the three that ensureUniqueImpl() tests together; the
    // helper is limited in size (see the static_assert after the class), and a bool of its own takes a byte
    //! true if a container of ocvec was reached through a weak reference (qore#7321)
    bool path_has_weak_step : 1 = false;
    // flag to suppress the recursive-reference scan of the target RObject in the destructor; set only when the
    // caller can guarantee that the set of objects reachable from the lvalue is unchanged (see
    // suppressObjectScan())
    bool no_object_scan : 1 = false;
    //! set when the lvalue was changed other than by the removal; see disableRemovalScanSkip()
    bool removal_no_skip : 1 = false;
    //! set when members were removed from an object; see objectRemoved()
    bool removal_object_reported : 1 = false;
    //! set when a value removed from an object needs a recursive-reference scan; see objectRemoved()
    bool removal_object_scan : 1 = false;
    //! set when the caller needs isWriteProtected(): only then is the variable that a reference names checked
    bool track_write_protection : 1 = false;
    //! set with read_access when the variable read could not have been written; see isWriteProtected()
    bool write_protected : 1 = false;
    //! true for the helper of an assignment (the for_assignment argument), whose store site has a retry (qore#7391)
    /** Every store site that makes a helper for an assignment tests isBindPending() after a failed store and makes the
        store again (see deferBinds()): the AST assignments (QoreAssignmentOperatorNode, QoreListAssignmentOperatorNode)
        and the IR, JIT and AOT stores, which also enable their retry with enableBindRetry().  The retry of an AST
        assignment thus costs its helper nothing.  Next to the flags above, in their padding (see rdt).
    */
    bool assignment_only : 1 = false;
    //! true if the path crossed an opaque reference to a list or a hash, or ends at one (see noteBehindOpaque())
    bool path_has_opaque_step : 1 = false;
#ifdef DEBUG
    //! true if the path is resolved for delete or remove (startRemovalPath())
    bool removal_path : 1 = false;
#endif
    // these two are set by every assignment and are bytes of their own: a bit is a read, a change and a write
    // flag if the changed value was a container before the assignment
    bool before = false;
    //! The kind of container whose value type produced the current lvalue's type, if any
    /** Assigning through a complex hash or list gives the target the container's value type, so
        a rejected assignment there can be explained by that value type.  Assigning to a plain
        variable, an object member, a hashdecl member, a return value or a cast cannot, and must
        not be reported as if a container were involved.  Only the two container element lvalue
        paths set this; every method that (re)binds the target resets it.
    */
    q_lvalue_vts_e value_type_source = QLVTS_None;
public:
    struct RegisteredCellWrite;
private:
    //! the write of a variable that a registered closure captured; valid only with ColdRegisteredCell, as
    //! registered_write is with ColdRegisteredWrite
    /** declared here, where the small members end at a word boundary: they are packed (the flags are bits, rdt and
        removal_scan_count come first) so that this pointer takes no more than the helper is allowed to have
        (see the static_assert after the class)
    */
    RegisteredCellWrite* registered_cell;
public:
    struct WeakRegisteredWrite;

    //! while it exists, the check of a value with the lock of the lvalue held hands the releases of objects and of
    //! captured variables over to the helper, which makes them after its locks (qore_weak_defer_release())
    /** The check of a conversion that needs code releases what it has made up to there, and such a release can wait for
        the lock of another thread, which waits for this one.  Only with a QoreConversionProbe that refuses code.
        Nothing is done if the helper holds the lock of lockWeakWrite(), whose end does the same.
    */
    class CheckReleaseScope {
    public:
        //! nothing is done if \a lvh is nullptr
        DLLLOCAL explicit CheckReleaseScope(LValueHelper* lvh) noexcept;

        DLLLOCAL ~CheckReleaseScope();

        CheckReleaseScope(const CheckReleaseScope&) = delete;
        CheckReleaseScope& operator=(const CheckReleaseScope&) = delete;

    private:
        LValueHelper* lvh;
    };
private:
    //! the bits of cold_flags (qore#7391)
    enum : uint16_t {
        //! the helper locked a list or a hash at a weak step of its path (see releaseOwnWeakLocks(), qore#7352)
        ColdHoldsWeakLocks = 1,
        //! bind_retry was allocated by this helper for a store site that has a retry, when its store recorded
        //! references; it is released after the locks if the store site does not take it (qore#7391)
        ColdBindRetryAllocated = 2,
        //! registered_write is set: the write of a member of a registered object (qore#7882)
        ColdRegisteredWrite = 16,
        //! an entry was added to vivified (qore#7882: tested with ColdRegisteredWrite in one instruction)
        ColdVivified = 32,
        //! the helper keeps values for lack of memory (pending_release, pending_values), which are valid only with
        //! this bit; released after the locks (qore#8081); set as well if the helper makes the releases that were
        //! handed over to the end of the lock of lockWeakWrite() (ownDeferredReleases())
        ColdPendingRelease = 64,
        //! registered_cell is set: the write of a variable that a registered closure captured (qore#7937)
        ColdRegisteredCell = 128,
        //! weak_registered is set: code that no sandbox governs changes a copy of a list or a hash of a registered
        //! graph that it reached through a weak reference, which is committed in the destructor (qore#8936)
        ColdWeakRegistered = 256,
        //! the path reached a member of a registered object or a variable that a registered closure captured, whatever
        //! the rule of its write (noteRegisteredPath()): the pinned lists and hashes of the value that the write leaves
        //! there, and the container that the source of a weak assignment designates, are marked as part of a registered
        //! graph (qore#8936); a flag of its own bit: the helper is limited in size, and a bit of its flags is free
        ColdRegisteredPath = 512,
        //! the helper holds the lock that serializes the changes of the list or hash that a weak reference designates
        //! (lockWeakWrite(), qore#9641); released before the lvalue's lock is
        ColdWeakWriteLocked = 1024,
        //! the terminal slot is a buffer element to write back
        ColdBufferElement = 2048,
        //! the path reached a member of an object with the rule of lent objects, whoever writes (setLentPath()): the
        //! value that the write stores holds no list or hash that a weak reference designates, and the lists and hashes
        //! that weak references in it designate are marked (qore#9701); no work of the destructor
        ColdLentPath = 4096,
        //! the new container has several alternatives, to be resolved by the next step or store
        ColdUnionChoice = 8192,
        //! the value to assign to a local variable is stored without the share copy (keepWeakContainer()); no work of
        //! the destructor (qore#9670)
        KeepWeakContainer = 16384,
        //! the work of the destructor with the lvalue's locks held: the bits above, tested with one instruction
        ColdLockedWork = ColdVivified | ColdRegisteredWrite | ColdRegisteredCell | ColdWeakWriteLocked,
        //! the work of the destructor after the locks: the bits above, tested with one instruction
        ColdDestructorWork = ColdHoldsWeakLocks | ColdBindRetryAllocated | ColdRegisteredWrite | ColdPendingRelease
            | ColdRegisteredCell | ColdWeakRegistered,
        //! the store site has a retry (enableBindRetry()); no work of the destructor (qore#7391)
        BindRetryEnabled = 4,
        //! bind_retry was given by the store site (setBindRetry()); no work of the destructor (qore#7391)
        BindRetryGiven = 8,
        //! the local variable that the helper was made for holds a reference (noteLocalReference()); no work of the
        //! destructor (qore#9670)
        LocalHoldsReference = 32768,
        //! bind_retry is valid
        BindRetrySet = ColdBindRetryAllocated | BindRetryGiven,
    };

#ifndef NDEBUG
    //! the container changed through the weak reference that the lvalue holds, whose changes are allowed while it is
    //! shared until the helper is destroyed (see viewWeakContainer())
    QoreListNode* weak_change_list = nullptr;
    QoreHashNode* weak_change_hash = nullptr;
    //! true if the helper designates the object that the lvalue holds after the lock of the container that holds the
    //! lvalue was released (releaseWeakWriteForObject()): the lvalue is not read again
    bool weak_object_view = false;
#endif
    //! the container that the weak reference held by the lvalue designates, which the helper designates instead of
    //! the lvalue (see viewWeakContainer()); not referenced: the helper holds it with the reference of lockWeakList()
    /** Constructed by viewWeakContainer(), or by leaveWeakContainer() with the value that the helper designated, which
        its temporaries keep; valid only while \a weak_target_view is set or \a qv points to it: a helper that does not
        change a weak reference's container does not initialize it (QoreValue is trivially destructible)
    */
    union {
        QoreValue weak_view;
    };
    static_assert(std::is_trivially_destructible_v<QoreValue>, "weak_view is never destroyed: QoreValue must be "
        "trivially destructible");


    //! objects other than \a robj that a value needing a scan was removed from; each holds a weak reference
    std::vector<RObject*> removal_objects;
    //! the objects removed by this write, which it still holds while it scans; see removedValue()
    QoreRemovedValueTracker removed_objects;

    //! the container that values are removed from; set by startContainerRemoval()
    const AbstractQoreNode* removal_container = nullptr;

    //! Creates a list for an indexed write, preserving a union slot for rollback (qore#9993)
    DLLLOCAL QoreListNode* vivifyList(size_t index);
    DLLLOCAL void trackUnionContainer(const QoreUnionTypeInfo* alternatives);
    DLLLOCAL int selectUnionContainer(const QoreValue* value, qore_type_t next);

    //! an entry created while navigating to the lvalue target
    /** a container entry (a hash key or list elements) or a container created for an lvalue slot that had no
        value.  A rejected assignment removes these in reverse order, so that the entries created to reach the
        target do not outlive it.  When an indexed write replaces another alternative of a union with a
        list, keep the previous value for rollback too.
    */
    struct VivifiedEntry {
        //! the hash that received a new key, if any
        qore_hash_private* hash = nullptr;
        //! the key created in \a hash
        std::string key;
        //! the list that was extended, if any
        qore_list_private* list = nullptr;
        //! the size \a list had before it was extended
        size_t list_size = 0;
        //! the lvalue slot that received a new container, if any
        QoreLValueGeneric* slot_val = nullptr;
        //! the value slot that received a new container, if any
        QoreValue* slot_qv = nullptr;
        //! restore a newly created union member if its operation fails (even after selection)
        bool rollback_on_error = false;
        //! the choices for the first store into this container, consumed before descending
        const QoreUnionTypeInfo* alternatives = nullptr;
        //! the alternative replaced by a container in a union slot (qore#9993)
        std::unique_ptr<ValueHolder> previous;
    };
    typedef std::vector<VivifiedEntry> vivvec_t;
    vivvec_t vivified;

    struct MemberLValue {
        ReferenceHolder<QoreObject> object;
        std::string member;
        ValueHolder value;
        //! the declaration of a member held in external storage with accessors; nullptr for the write gate
        const QoreMemberInfo* accessor_info;
        //! the member that the path read before this one with an accessor or a read gate, if any (keepGateValues())
        std::unique_ptr<MemberLValue> prev;
        bool write_back = true;
        //! false for the target of an assignment, whose value is not read
        bool value_read = false;
        //! for a static variable, the declaration takes the place of the object and member name
        QoreVarInfo* static_var = nullptr;

        DLLLOCAL MemberLValue(QoreVarInfo& var, ExceptionSink* xsink)
            : object(xsink), value(xsink), accessor_info(nullptr), write_back(false), value_read(true),
            static_var(&var) {
        }

        DLLLOCAL MemberLValue(QoreObject* obj, const char* name, const QoreMemberInfo* accessor_info,
                ExceptionSink* xsink)
            : object(static_cast<QoreObject*>(obj->refSelf()), xsink), member(name), value(xsink),
            accessor_info(accessor_info) {
        }

        //! out of line and cold: inline, the destructor of each helper would hold the code that releases the chain
        DLLLOCAL ~MemberLValue();
    };
    std::unique_ptr<MemberLValue> member_lvalue;

    //! keeps the values that the path read with accessors and read gates for the next round of the store (qore#9641)
    DLLLOCAL void keepGateValues();

    //! drops the write-back to accessors and write gates of a store that is made again
    DLLLOCAL void dropWriteBack();
public:
    //! The write of a member of an object that a process-wide registration accepted (qore#7882)
    /** Set up by qore_object_private::checkSharedLValueChange() for the object whose member the lvalue writes, and
        bound to the member by qore_object_private::bindMemberLValue():
        the lvalue works on \a temp, a copy of the member's value (a container of it is copied when it is changed, as
        \a temp holds a reference to it), which ~LValueHelper() commits to \a slot, with the object's lock still held:
        - for trusted (governed) code, only if the new value is plain data or registered objects and drops no object
          or code that the member held (qore_registered_changes_check())
        - for code that no sandbox governs, once the whole graph of the new value is marked as registered
          (QoreRegisteredMarkWalk): the walk takes no lock that another thread holds while the thread holds the
          object's lock; for one that it would wait for, the object's lock is released while the thread waits, and
          the change is then made only if the member still holds the value that the copy was made from

        Otherwise the member keeps its value and SANDBOX-REGISTRATION-ERROR is raised (fails closed).  A path that goes
        on to another object leaves the member unchanged (the object is changed, not the reference to it): the write
        is then dropped, and the other object's own rule applies; a path that follows a reference that the member holds
        is refused to trusted (governed) code, and leaves the write for code that no sandbox governs.

        For code that no sandbox governs, the copy is made of the value that the write changes, not of the whole member
        (qore#9408): each step of the path into a hash or a list that the member holds alone (no other value holds it)
        moves the transaction down to the element that the step reaches (descendRegisteredWrite(),
        bindDescendedRegisteredWrite()), so the containers on the path are not copied, \a slot is the element, and
        only its new value is marked: the rest of the member is unchanged, and so marked already.  An entry that a step
        created for the write is removed again if the write is refused.  If the walk has to release the object's lock,
        the transaction is first made a copy of the member again (undescendRegisteredWrite()): the copies of the
        containers on the path take the new value and the entries created, which are removed from the member, so that
        no other thread sees the change before it is made.  The change of trusted (governed) code is checked against
        the whole member, as its bound and the objects that it must not drop are those of the member
    */
    struct OwnerCopies;

    struct RegisteredMemberWrite {
        //! The copies that the write made of the containers of its value (see OwnerCopies)
        OwnerCopies* copies = nullptr;
        //! A step of the path from the member to \a slot (descendRegisteredWrite())
        struct DescendedStep {
            //! the container of the step (the member's value for the first step)
            AbstractQoreNode* con;
            //! the key of the element in a hash
            std::string key;
            //! the index of the element in a list
            size_t index;
        };
        //! the registered object
        qore_object_private* obj;
        //! the name of the member, for the exception
        std::string member;
        //! the member's value in the object, or nullptr while the lvalue is not bound to it yet
        QoreValue* slot = nullptr;
        //! the copy that the lvalue changes, committed to the member if the change passes; for a member held in
        //! external storage, the value before the write (trusted, governed, code)
        QoreValue temp;
        //! the member's value when the lvalue was bound to it, referenced: the copy was made from it
        QoreValue orig;
        //! the member hash of the object that holds the member (see markRegisteredWrite())
        const QoreHashNode* slot_hash = nullptr;
        //! the walk that marks the graph of the new value of code that no sandbox governs, or nullptr; released once
        //! the lvalue's locks are released, as the release of what it keeps can run destructors
        QoreRegisteredMarkWalk* walk = nullptr;
        //! true for a write whose new value is checked before it is committed (\a reg, \a lent), false for one of code
        //! that no sandbox governs, whose new value is marked
        bool governed;
        //! true if the rule of a registered object checks the value: trusted (governed) code (qore#7882)
        bool reg;
        //! true if the rule of a lent object checks the value: code that does not own it (qore#9701)
        bool lent;
        //! true if the rule of a lent object refused the write, for the exception
        bool lent_refused = false;
        //! true if the exception of the write of governed code was raised already (a refusal before the commit, or
        //! a limit or a cancellation that stopped its check)
        bool governed_raised = false;
        //! a reference to the object, taken the first time that its lock is released during the write and released
        //! with no lock of the lvalue held, or nullptr: its release can take the object's lock (an object in a
        //! recursive set) or run its destructor, so it is never released while the lvalue holds the object's lock
        //! (qore#7882)
        QoreObject* held = nullptr;
        //! the member's own value in the object (\a slot is an element of it once the transaction was moved down)
        QoreValue* member_slot = nullptr;
        //! the path from the member to \a slot, once the transaction was moved down (qore#9408)
        std::vector<DescendedStep> path;
        //! the number of entries created on the path (\a vivified) when the transaction was first moved down
        size_t viv_mark = 0;
        //! true once the transaction was moved down the path (qore#9408)
        bool descended = false;
        //! true from the move of the transaction down to the binding of the element that the step reaches; still set
        //! once the lvalue ends if the step bound no element (nothing was written); set again if the entries that the
        //! lvalue created are removed, as the element may be gone with them (rollbackVivification())
        bool descend_pending = false;
#ifdef DEBUG
        //! true once entries that the lvalue created were removed while the write was bound to an element: the element
        //! may be gone with them, so the write must not be made (asserted in finishRegisteredWrite())
        bool entries_removed = false;
#endif
        //! true once the transaction that was moved down was made a copy of the member again
        //! (undescendRegisteredWrite()): the entries created from \a viv_mark on are those of the copy
        bool undescended = false;
        //! true once the new value is in the object
        bool committed = false;

        DLLLOCAL RegisteredMemberWrite(qore_object_private* obj, const char* mem, bool governed, bool reg, bool lent)
                : obj(obj), member(mem ? mem : ""), governed(governed), reg(reg), lent(lent) {
        }

        //! Checks the new value of a governed write by the rules that apply to it; returns as
        //! qore_registered_changes_check()
        DLLLOCAL int check(const QoreValue& ov, const QoreValue& nv, QoreWeakTargetHolder& held, std::string& desc,
                ExceptionSink* xsink);

        //! Raises the exception of the refusal of a governed write: \a what is the change, without the member
        DLLLOCAL void raise(const char* what, const char* reason, ExceptionSink* xsink) const;

        DLLLOCAL ~RegisteredMemberWrite();

        //! takes the reference in held, once
        DLLLOCAL void holdObject();
    };
    //! the write of a member of a registered object; see RegisteredMemberWrite
    /** Owned by the helper, which deletes it in its destructor; valid only with ColdRegisteredWrite, which is set with
        it: it is not initialized otherwise, so that the construction of a helper (every assignment) does not store it,
        and it is read only when ColdRegisteredWrite is set
    */
    RegisteredMemberWrite* registered_write;

    //! The write of a variable that a registered closure captured (qore#7937)
    /** Set up by ClosureVarValue::getLValue() for a variable with ClosureVarValue::registered, with the variable's lock
        held: the lvalue works on \a temp, a copy of the variable's value, which ~LValueHelper() commits to the variable
        with the lock still held, as for RegisteredMemberWrite
        - for trusted (governed) code, only if the new value is plain data or registered objects and drops no object or
          code that the variable held (qore_registered_changes_check())
        - for code that no sandbox governs, once the whole graph of the new value is marked as registered; if another
          thread holds a lock that the walk needs, the variable's lock is released while the thread waits, and the
          change is then made only if the variable still holds the value that the copy was made from

        Otherwise the variable keeps its value and SANDBOX-REGISTRATION-ERROR is raised (fails closed).  A path that
        goes on to another object leaves the variable unchanged: the write is dropped and that object's own rule applies.
    */
    struct RegisteredCellWrite {
        //! the variable, referenced
        ClosureVarValue* cell;
        //! the copy that the lvalue changes, committed to the variable if the change passes
        QoreValue temp;
        //! the variable's value when the lvalue was bound to it: the copy was made from it
        QoreValue orig;
        //! the walk that marks the graph of the new value of code that no sandbox governs, or nullptr
        QoreRegisteredMarkWalk* walk = nullptr;
        //! true for trusted (governed) code, false for code that no sandbox governs
        bool governed;
        //! true if the exception of the write was raised
        bool raised = false;
        //! the containers that the write changed in place through weak container references (code that no sandbox
        //! governs), referenced; the walk marks them with the new value
        std::vector<QoreValue> weak_targets;
        //! the object of the lvalue's path when it was bound to the variable (the holder of a reference that the path
        //! went through to the variable, or nullptr): not an object that the path went on to after the variable
        //! (qore#9043)
        RObject* bound_robj = nullptr;
        //! the copies that the write made of the containers of its value (see OwnerCopies)
        OwnerCopies* copies = nullptr;
        //! true once the new value is in the variable
        bool committed = false;
        //! the write of a registered variable that the path went through before it reached this one by a reference
        //! that the value of that variable held, or nullptr: it is dropped (the reference designates this variable,
        //! and that variable's value is not changed), and released with this one (qore#9043)
        RegisteredCellWrite* dropped = nullptr;

        DLLLOCAL RegisteredCellWrite(ClosureVarValue* cell, bool governed);
        DLLLOCAL ~RegisteredCellWrite();
    };

    //! Sets up the write of the variable \a cell, which a registered closure captured, and binds the lvalue to a copy
    //! of its value; its lock is held; see RegisteredCellWrite.  Raises an exception and returns -1 if the write is
    //! refused.  \a val is the variable's value and \a ti its type.
    DLLLOCAL int setRegisteredCellWrite(ClosureVarValue* cell, QoreLValueGeneric& val, const QoreTypeInfo* ti);

    //! The change of code that no sandbox governs of lists and hashes of a registered graph that the path reached
    //! through weak references (qore#8936)
    /** A list or a hash that a registered object or a registered captured variable holds and that a weak reference
        designates (qore_weak_target_mark_registered()) is changed through a copy, as the value of a member is (see
        RegisteredMemberWrite): the copy holds a reference to each container of the original, so that every
        container that the change reaches is copied before it is changed; a pinned container that only the original
        and the copy hold is recorded when it is copied (noteWeakRegisteredCopy()), as a weak reference to it must see
        the change.  In the destructor, with the lvalue's locks held, the graph of each copy is marked first; only when
        all of them are marked (waiting, with the lvalue's lock released, for a lock that another thread holds; see
        markWeakRegisteredCopies()) are the changes applied to the originals, key by key or element by element, in
        place: each original keeps its identity, the entries of its hash and its pinned containers (a recorded copy that
        the copy of its parent holds where the original of the parent holds its original is applied to that original,
        which stays in place), so that every reference and iterator that designates them stays valid.  If a graph
        cannot be marked, nothing is applied, with an exception, and the originals are unchanged (fails closed); lack
        of memory ends the process (ExceptionSink::outOfMemory()), so no partial change can be observed.
    */
    struct WeakRegisteredWrite {
        struct Entry {
            //! the original container, with a reference of the entry
            AbstractQoreNode* orig;
            //! the copy that the path changes: a copy made by weakRegisteredTarget() is held by the helper's weak
            //! locks, a copy recorded by noteWeakRegisteredCopy() by the copy of its parent container (and, if the path
            //! replaces it there, by the helper's temporaries); no reference of the entry, so that the path can change
            //! it in place
            AbstractQoreNode* copy;
            //! true for a copy made by weakRegisteredTarget(), which is always applied; a recorded copy is applied only
            //! if the copy of its parent still holds it when the parent is applied (reached)
            bool root;
            //! the commits of changes of the original when the copy was made (weak_registered_commits())
            uint16_t commits;
            //! set when the copy of the parent of a recorded copy is applied and holds it
            bool reached = false;
        };
        std::vector<Entry> entries;
        //! the values that the originals held and that the changes replaced or removed, released after the locks
        std::vector<QoreValue> released;
        //! the walk that marked the graphs of the copies (markWeakRegisteredCopies()), which holds the values that it
        //! read until it is released after the locks, as their release can run a destructor; owned, deleted by
        //! releaseWeakRegistered()
        QoreRegisteredMarkWalk* walk = nullptr;
    };

    //! Returns the container that the path changes for the list or hash \a n of a registered graph that the lvalue's
    //! weak reference designates: nullptr with SANDBOX-REGISTRATION-ERROR raised for code that a sandbox governs,
    //! otherwise a copy (see WeakRegisteredWrite); takes the reference \a n, which the helper holds until it is
    //! destroyed; may throw std::bad_alloc
    //! the state of the copies that the lvalue changes (valid with ColdWeakRegistered), kept in a table of the thread
    DLLLOCAL __attribute__((cold)) WeakRegisteredWrite* weakRegistered() const noexcept;

    DLLLOCAL __attribute__((cold)) AbstractQoreNode* weakRegisteredTarget(AbstractQoreNode* n);

    //! Commits the copies of weak_registered, with the lvalue's locks held: marks the graph of each copy, and applies
    //! the changes to the originals only if all of them are marked (qore#8936); raises no C++ exception
    DLLLOCAL __attribute__((cold)) void commitWeakRegistered() noexcept;

    //! Returns true if another change of an original of weak_registered was committed after its copy was made; called
    //! with the lock of the changes through weak references held
    DLLLOCAL __attribute__((cold)) bool weakRegisteredChanged() const noexcept;

    //! Marks the graphs of the root copies of weak_registered for commitWeakRegistered(); returns -1 with the exception
    //! raised if one cannot be marked in full
    /** With the lvalue's lock held, the walk takes no lock that another thread holds; when it would, the lvalue's lock
        is released while the thread waits for that lock and taken again (as for a write of a registered member), and
        the change is refused if another change of one of the originals was committed meanwhile
    */
    DLLLOCAL __attribute__((cold)) int markWeakRegisteredCopies() noexcept;

    //! Releases weak_registered, the references that it holds and the values that the commit replaced, with no lock of
    //! the lvalue held
    DLLLOCAL __attribute__((cold)) void releaseWeakRegistered();

    //! Records the copy-on-write copy of the pinned container \a orig that the copy of a container of a registered
    //! graph changed through a weak reference held with \a orig (see WeakRegisteredWrite): the change is applied to
    //! \a orig; called with room for the entry reserved; takes a reference to \a orig
    DLLLOCAL __attribute__((cold)) void noteWeakRegisteredCopy(AbstractQoreNode* orig, AbstractQoreNode* copy) noexcept;

    //! Returns true if the copy-on-write copy of \a n is recorded (see noteWeakRegisteredCopy()), with room for the
    //! entry reserved; may throw std::bad_alloc
    DLLLOCAL __attribute__((cold)) bool reserveWeakRegisteredCopy(const AbstractQoreNode* n);

    //! The copies that a write of a member of a registered object, or of a registered captured variable, made of the
    //! lists and hashes on its path (qore#9052)
    /** The write changes a copy of the value (see RegisteredMemberWrite), so every container that it changes is copied
        first, and the commit would store the copies: the weak references to the originals would then designate lists
        and hashes that the owner no longer holds.  Without the registration, a container that only its owner holds is
        changed in place.  So the copies of the containers that nothing but the owner's value (and the transaction)
        holds are recorded from the value itself downwards, and, if a weak reference designates one of the originals,
        the contents of the copies are given to the originals once the write is committed, and the owner holds the
        originals again (restoreOwnerContainers()).  A container that something else holds as well is copied by the rule
        of a shared container, as without the registration; also one that another thread took while the write waited,
        and then every container below it, which that thread reaches through it.

        A change that was made to one of the originals through a weak reference after it was copied would be lost: the
        write is refused then (ownerCopiesChanged()), and the commit is counted in the originals, so that a change
        through a weak reference that waits with a copy of its own is refused in turn (see
        markWeakRegisteredCopies()).
    */
    struct OwnerCopies {
        struct Entry {
            //! the original container, with a reference of the entry
            AbstractQoreNode* orig;
            //! the copy, held by the new value (or by the helper's temporaries if the operation replaced it there)
            AbstractQoreNode* copy;
            //! the count of the commits of changes through weak references of the original when it was copied
            uint16_t commits;
            //! only the owner's value held the original, and so on up to the value itself
            bool sole;
            //! the write keeps a second copy of the original, which holds what the original holds as well (see
            //! copyOnWriteNode())
            bool second = false;
            //! set when the contents of the copy of its parent are given to the original of its parent
            bool reached = false;
            //! the reference count of the original once it was copied: the write itself keeps every reference that it
            //! has until the lvalue's locks are released, so another count at the commit means that something else took
            //! the original while the write waited with its lock released (or released it)
            int refs = 0;
        };
        std::vector<Entry> list;

        //! the references to the originals are released with no lock of the lvalue held, or are not the last ones
        DLLLOCAL ~OwnerCopies();
    };

    //! Returns the place of the copies of the write that the lvalue is in, or nullptr if it is in none, or if the path
    //! went on through a weak reference (qore#9052)
    DLLLOCAL __attribute__((cold)) OwnerCopies** ownerCopies() const noexcept;

    //! Returns true if nothing but the value that the write changes, and the write's own references, holds \a n, the
    //! container that the lvalue holds (qore#9052)
    DLLLOCAL __attribute__((cold)) bool ownerHoldsAlone(const OwnerCopies* c, const AbstractQoreNode* n) const noexcept;

    //! Makes room to record a copy in \a c; may throw std::bad_alloc
    DLLLOCAL __attribute__((cold)) static void reserveOwnerCopy(OwnerCopies*& c, size_t n = 1);

    //! Returns true if a change of an original of \a c was made through a weak reference since it was copied
    DLLLOCAL __attribute__((cold)) static bool ownerCopiesChanged(const OwnerCopies* c) noexcept;

    //! Counts the commit of a write of the owner in the containers that weak references designate: the originals of
    //! \a c, and the value \a old that the write replaces
    DLLLOCAL __attribute__((cold)) static void noteOwnerCommit(const OwnerCopies* c, const QoreValue& old) noexcept;

    //! Gives the contents of the copies of the committed write to the originals, if a weak reference designates one of
    //! them, and the originals to their owner, with the lvalue's locks held (see OwnerCopies)
    DLLLOCAL __attribute__((cold)) void restoreOwnerContainers() noexcept;

    //! Marks the pinned lists and hashes of the value that a write of a registered path leaves (see registered_path),
    //! with the lvalue's locks held; raises an exception if it cannot mark them for lack of memory
    DLLLOCAL __attribute__((cold)) void markRegisteredPathValue() noexcept;

    //! Marks the whole graph of the new value of a write of code that no sandbox governs before it is committed, with
    //! the object's lock held (see RegisteredMemberWrite); raises SANDBOX-REGISTRATION-ERROR and returns -1 if it
    //! cannot be marked in full; may throw std::bad_alloc
    DLLLOCAL int markRegisteredWrite(RegisteredMemberWrite& rw);

    //! Sets up the write of a member of the registered object \a obj; see RegisteredMemberWrite
    //! \a reg and \a lent: the rules that check a governed write; see RegisteredMemberWrite
    DLLLOCAL void setRegisteredWrite(qore_object_private* obj, const char* mem, bool governed, bool reg, bool lent);

    //! Binds the lvalue to the member value \a slot of the registered object of the write set up for it
    DLLLOCAL void bindRegisteredWrite(QoreValue& slot, const QoreTypeInfo* ti);

    //! Drops the write of a member of a registered object that is not \a obj, as the path goes on to \a obj through a
    //! write gate or accessors (a path that goes on to another object's member is dropped when the lvalue ends, see
    //! finishRegisteredWrite())
    DLLLOCAL void dropRegisteredWrite(const qore_object_private* obj) {
        if ((cold_flags & ColdRegisteredWrite) && registered_write->obj != obj) [[unlikely]] {
            dropRegisteredWriteIntern();
        }
    }

    //! Returns true if the write of a member of a registered object is set up (see setRegisteredWrite())
    DLLLOCAL bool hasRegisteredWrite() const {
        return cold_flags & ColdRegisteredWrite;
    }

    //! Moves the transaction of the write of a member of a registered object from the container that the lvalue is
    //! at down to the element of it that the step reaches (qore#9408); called by a step into a hash or a list before
    //! it makes the container unique, which it then is; returns true if it was moved: the step then calls
    //! bindDescendedRegisteredWrite() with its result
    /** The transaction is moved only for code that no sandbox governs, from a container that the write has not changed
        (the copy still holds the value that the member, or the element, holds) and that no other value holds, and not
        for a path resolved for a removal, only to be read, or as the source of a weak assignment
    */
    DLLLOCAL bool descendRegisteredWrite(bool for_remove) {
        if ((cold_flags & ColdRegisteredWrite) && qv == &registered_write->temp) [[unlikely]] {
            return descendRegisteredWriteIntern(for_remove);
        }
        return false;
    }

    //! Binds the transaction that descendRegisteredWrite() moved to the element that the step bound (a key of a hash
    //! with \a key, or an element of a list with \a index) of the container \a con; returns \a rc (the step's
    //! result), or -1 if an exception was raised
    DLLLOCAL __attribute__((cold)) int bindDescendedRegisteredWrite(int rc, AbstractQoreNode* con, const char* key,
            size_t index);

private:
    DLLLOCAL QORE_INTERN_NOINLINE void dropRegisteredWriteIntern();
    //! See descendRegisteredWrite()
    DLLLOCAL __attribute__((cold)) bool descendRegisteredWriteIntern(bool for_remove);
    //! Makes the transaction that was moved down the path a copy of the member again, before the object's lock is
    //! released during the walk (qore#9408): the containers on the path are copied, the copy of the last one takes the
    //! new value, and the entries created on the path are removed from the member; may throw std::bad_alloc
    DLLLOCAL __attribute__((cold)) void undescendRegisteredWrite(RegisteredMemberWrite& rw);
    //! Removes the entries that the write of a member of a registered object created for a refused write (qore#9408):
    //! the one that the last step of the path created in the member, if any; the others are in the new value, which
    //! is released
    DLLLOCAL __attribute__((cold)) void removeRefusedRegisteredEntries(RegisteredMemberWrite& rw);
    //! Removes the entries created for the lvalue from the last one back to entry \a mark
    DLLLOCAL void rollbackVivificationTo(size_t mark);

    //! Commits or refuses the write of a member of a registered object, with the lvalue's locks still held; the
    //! objects to mark as registered once the locks are released are added to \a mark (qore#7882)
    DLLLOCAL QORE_INTERN_NOINLINE void finishRegisteredWrite();
    //! Leaves the write of a member of a registered object for a reference that the member holds: refused (an
    //! exception, -1) for trusted (governed) code, dropped for code that no sandbox governs (qore#7882)
    DLLLOCAL QORE_INTERN_NOINLINE int leaveRegisteredWriteForReference();
    //! Releases the write of a member of a registered object after the lvalue's locks (qore#7882)
    DLLLOCAL QORE_INTERN_NOINLINE void releaseRegisteredWrite();
    //! Checks the value that the write gate or the accessors of a member of a registered object get for trusted
    //! (governed) code; returns true if it is refused (an exception is raised) (qore#7882)
    DLLLOCAL QORE_INTERN_NOINLINE bool checkRegisteredGateWrite();
    //! Commits or refuses the write of a registered closure's variable, with the lvalue's locks still held (qore#7937)
    DLLLOCAL QORE_INTERN_NOINLINE void finishRegisteredCellWrite();
    //! Marks the graph of the new value of code that no sandbox governs before it is committed; see
    //! markRegisteredWrite() (qore#7937)
    DLLLOCAL int markRegisteredCellWrite(RegisteredCellWrite& rw);
    //! Releases the write of a registered closure's variable after the lvalue's locks (qore#7937)
    DLLLOCAL QORE_INTERN_NOINLINE void releaseRegisteredCellWrite();
    //! called once, before the root of the lvalue (a variable, a member of self, a static class variable or a
    //! reference) is resolved and locked, when the keys and indices of the path to it have been evaluated (see the
    //! constructor with a root hook); a non-zero return value stops the resolution of the lvalue
    int (*root_hook)(void*) = nullptr;
    //! the argument of root_hook
    void* root_hook_arg = nullptr;
public:
    //! a key or an index of the path to the root that evalPathKeys() evaluated
    struct PathKey {
        QoreValue value;
        //! true if the helper owns a reference to the value
        bool needs_deref = false;
    };
    //! the keys and indices of a path that evalPathKeys() evaluated, the one nearest the root first
    /** The store lives in the frame of the outermost step of the path, only for a path whose keys are evaluated first
        (qore#5753); a path of up to BufSize keys is held without an allocation.
    */
    struct PathKeyStore {
        static constexpr size_t BufSize = 8;
        //! the keys of a path of up to BufSize keys, constructed when they are written (the first count are valid)
        alignas(PathKey) unsigned char buf[BufSize * sizeof(PathKey)];
        std::vector<PathKey> more;
        size_t count = 0;

        DLLLOCAL PathKey* data() {
            return more.empty() ? reinterpret_cast<PathKey*>(buf) : more.data();
        }
    };
    static_assert(std::is_trivially_destructible<PathKey>::value, "the keys are not destroyed in the buffer");

private:
    //! the keys of the path being resolved, if they were evaluated first
    PathKeyStore* path_keys = nullptr;

    //! takes the key at the end of the evaluated keys of the path; returns false if there is none
    DLLLOCAL bool takePathKey(ValueOptionalRefHolder& holder) {
        if (!path_keys || !path_keys->count) {
            return false;
        }
        PathKey& key = path_keys->data()[--path_keys->count];
        holder.setValue(key.value, key.needs_deref);
        return true;
    }

    //! releases the evaluated keys of the path that no step took
    DLLLOCAL void clearPathKeys();

    //! returns the keys of the lvalue path \a n, the one nearest the root first, if they are evaluated before it is
    //! resolved: at least two of them need an evaluation, so that their order can be observed; cached in \a cache,
    //! the cache of the last step of the path
    DLLLOCAL static const QoreLValuePathKeys* getPathKeys(QoreLValuePathKeyCache& cache, const QoreValue& n);

    //! evaluates the keys of the path \a n, whose last step's key cache is \a cache, from the root out if it needs
    //! it, and then resolves the step with \a step; returns -1 on error
    /** Out of line, so that a path that does not need it costs nothing more than the test of its cache
    */
    template <typename Step>
    DLLLOCAL int doStepWithPathKeys(const QoreValue& n, QoreLValuePathKeyCache& cache, Step step);

    //! the evaluation of the keys of the path at its outermost step, and the release of the keys left
    class PathKeyScope;
    friend class PathKeyScope;

    //! evaluates the keys and indices of the path \a n to the root, from the root out, into path_keys
    /** As the other execution modes and the expression as a value do: <tt>h.(k1()).(k2())[i()] = v</tt> evaluates
        k1(), k2() and i() in this order.  Nothing is evaluated unless at least two keys need an evaluation, as the
        order cannot be observed otherwise; each key is a statement of its own, whose temporaries are released when
        it has been evaluated.

        @return -1 if a key raised an exception, 0 if not
    */
    DLLLOCAL int evalPathKeys(const QoreLValuePathKeys& keys);

    //! runs the root hook once, if any; returns its return value, or 0 if there is no hook
    DLLLOCAL int runRootHook() {
        if (root_hook) {
            int (*hook)(void*) = root_hook;
            root_hook = nullptr;
            return hook(root_hook_arg);
        }
        return 0;
    }
    //! set when the source of a weak assignment reaches a step that an lvalue cannot take: the value reached and the
    //! steps left, which the caller reads after the lvalue is released (see WeakSourceRead, qore#7351)
    std::unique_ptr<WeakSourceRead> weak_source_read;
    //! the value of the local variable that the helper resolved, if any (setLocalVariableLValue()): an assignment to it
    //! moves a weakly designated container that nothing else holds, as any other share point copies it (qore#7342)
    const QoreLValueGeneric* local_var_lvalue = nullptr;
    //! the declared types of the references resolved on a path resolved for delete or remove that name the current
    //! value: the one deciding whether the value can be a list<*T> (ref_list_type) and the one deciding whether it
    //! can be a container with a widened element or value type (ref_decl_type); set up by startRemovalPath(), set by
    //! noteReferenceType(), consumed by the next container of the path (pushPathContainer()), and dropped at an
    //! object; not set up or used on other paths (qore#6435)
    const QoreTypeInfo* ref_list_type;
    const QoreTypeInfo* ref_decl_type;

    RObject* robj = nullptr;
    //! only the last static variable on the path is written back; member_lvalue owns all the values
    MemberLValue* static_var_lvalue = nullptr;
    // A terminal lvalue is either a buffer element or a hash key, never both. Keep the helper's size unchanged.
    struct BufferTarget {
        QoreBufferNode* buffer;
        size_t index;
    };
    struct HashTarget {
        const char* key;
        const TypedHashDecl* decl;
    };
    union {
        BufferTarget buffer_target;  // ColdBufferElement
        HashTarget hash_target;      // QLVTS_Hash or QLVTS_HashDecl
    };
    QoreValue buffer_lvalue_value;

public:
    QoreLValueGeneric* val = nullptr;
    QoreValue* qv = nullptr;
    const QoreTypeInfo* typeInfo = nullptr;


private:
    //! the retry of the store that this helper makes: given by the store site (BindRetryGiven) or allocated for a
    //! store site that has a retry (ColdBindRetryAllocated); valid only with one of these bits of cold_flags, and not
    //! initialized by the constructors, so that the helper of a store that records no reference costs nothing for it
    //! (qore#7391)
    QoreBindRetry* bind_retry;

public:
    DLLLOCAL LValueHelper(const ReferenceNode& ref, ExceptionSink* xsink, bool for_remove = false,
        bool for_assignment = false);
    DLLLOCAL LValueHelper(const QoreValue& exp, ExceptionSink* xsink, bool for_remove = false,
        bool for_assignment = false);
    //! The AST integer pre-increment inlines the lookup and increment together (qore#7256).
    struct InlineExpression {};
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE LValueHelper(InlineExpression, const QoreValue& exp, ExceptionSink* xsink,
            bool for_remove = false, bool for_assignment = false) : vl(xsink), assignment_only(for_assignment) {
        if (for_remove) {
            startRemovalPath();
        }
        // exp can be 0 when called from LValueRefHelper if the attach to the Program fails, for example
        if (!exp.isNothing() && exp.hasNode()) {
            try {
                doLValue(exp, for_remove);
            } catch (...) {
                constructionFailed();
                throw;
            }
        }
    }
    //! resolves the lvalue \a exp and calls \a hook with \a hook_arg once, before its root is resolved and locked
    /** The keys and indices of the path to the root are evaluated before the hook is called, in the order in which
        the other constructors evaluate them; code that the hook runs, such as the selectors of a remove or delete
        expression, can read the lvalue without its lock (qore#5696).  The hook is not called if the evaluation of a
        key or an index raises an exception; it must not raise exceptions in \a xsink, which the resolution of the
        lvalue that follows it uses.  If the hook returns a non-zero value, the root is not resolved, and the helper
        holds no lvalue, without an exception in \a xsink.
    */
    DLLLOCAL LValueHelper(const QoreValue& exp, ExceptionSink* xsink, bool for_remove, int (*hook)(void*),
        void* hook_arg);
    DLLLOCAL LValueHelper(const ReferenceNode& ref, RuntimeConfig& rc, ExceptionSink* xsink, bool for_remove = false,
        bool for_assignment = false);
    DLLLOCAL LValueHelper(const QoreValue& exp, RuntimeConfig& rc, ExceptionSink* xsink, bool for_remove = false,
        bool for_assignment = false);

    //! enables the retry of the store that this helper makes, for a store site that tests isBindPending() (qore#7391)
    /** A store whose check records references then stores nothing, and assign() returns -1 with no exception and
        isBindPending() true; without it, the store fails closed (see deferBinds()).  The helper of an assignment
        (assignment_only) has a retry without it.
    */
    DLLLOCAL void enableBindRetry() {
        cold_flags |= BindRetryEnabled;
    }

    //! a container that a weak reference designates is assigned to the local variable as it is, not as a copy
    /** For the store of the value of a += of the local (QoreIRAddAssignValue): the operation has already copied it if
        the local takes a copy (qore_rt_add_assign_stored_value()), and a use of the value holds a reference to it,
        which would make it look shared (qore#9670)
    */
    DLLLOCAL void keepWeakContainer() {
        cold_flags |= KeepWeakContainer;
    }

    //! the local variable that the helper was made for holds a reference: the helper designates another lvalue
    DLLLOCAL void noteLocalReference() {
        cold_flags |= LocalHoldsReference;
    }

    //! returns true if the local variable that the helper was made for holds a reference
    /** A value converted for the type of the variable itself has not been checked for the lvalue assigned then: a
        destructor that the operation ran can have assigned the reference after the conversion (qore#9670)
    */
    DLLLOCAL bool localHoldsReference() const {
        return cold_flags & LocalHoldsReference;
    }

    //! returns true if the store failed because its check recorded references to bind (see enableBindRetry())
    /** Tested only after assign() (or the operation that assigns) failed; the retry is allocated only then
    */
    DLLLOCAL bool isBindPending() const {
        return (cold_flags & ColdBindRetryAllocated) && bind_retry->isPending();
    }

    //! returns true if the store has to be made again, whoever holds its retry
    DLLLOCAL bool isRetryPending() const {
        return (cold_flags & BindRetrySet) && bind_retry->isPending();
    }

    //! leaves the store to be made again with a copy of the members of its operand \a o (qore#9641)
    /** For += of an object to a hash that is changed with a lock held (see QoreBindRetry::setOperandCopy()).
        Nothing is stored: the entries created to reach the target are removed.  The caller returns with no exception,
        and the store site, which has a retry, tests isBindPending().
    */
    DLLLOCAL void deferOperandCopy(QoreObject* o);

    //! returns true if the store is made again with a copy of the members of its operand (see deferOperandCopy())
    DLLLOCAL bool hasOperandCopy() const {
        return (cold_flags & BindRetrySet) && bind_retry->getOperandCopy();
    }

    //! leaves the store to be made again with its operand \a n converted with no lock held (qore#9670)
    /** For a conversion that runs Qore code, which does not run with the lock of the changes through weak references
        held, or that reads an iterator with an lvalue lock held (see QoreReferenceBind.h).  Nothing is stored, as in
        deferBinds(), and the retry of the store takes \a n.
        See QoreBindRetry::setConversion() for the arguments.

        @return -1 in every case: with no exception if the store is made again
    */
    DLLLOCAL int deferConversion(QoreValue& n, QoreStoreConversion::Kind kind, const QoreTypeInfo* type,
            const TypedHashDecl* context, const char* desc, const LexicalSemanticPolicy* policy, bool native);

    //! returns true if the store can be made again (see allocBindRetry())
    DLLLOCAL bool canRetry() const {
        return (cold_flags & (BindRetrySet | BindRetryEnabled)) || assignment_only;
    }

    //! returns true if the operand of the store has been converted with no lock held (see deferConversion())
    DLLLOCAL bool hasConversion() const {
        return (cold_flags & BindRetrySet) && bind_retry->hasConversion();
    }

    //! returns true if the values that an operation adds to the lvalue's container are checked for a conversion that
    //! runs Qore code before the container is changed, or if the operand has been converted already (qore#9670)
    DLLLOCAL bool operandMayRunCode() const {
        return hasConversion() || (holdsWeakWrite() && operandMayRunCodeIntern());
    }

    //! operandMayRunCode() for a helper that holds the lock of the changes through weak references
    DLLLOCAL QORE_INTERN_COLD bool operandMayRunCodeIntern() const;

    //! returns true if the conversion of a value for the lvalue's type is made by checkTypesMayBind() (qore#9670)
    DLLLOCAL QORE_INTERN_COLD bool assignmentMayRunCode() const;

    //! hands the pending retry to \a retry and releases the helper with its locks, as its destructor does (qore#7391)
    /** The helper is left empty, as made by LValueHelper(ExceptionSink*, bool): the store site makes the store again
        in it or with helpers of its own.  Out of line and cold.
    */
    DLLLOCAL void releaseForBindRetry(QoreBindRetry& retry);

    //! gives the helper the state of \a retry for a round of a store made again in it (qore#7391)
    /** The helper releases it after its locks unless the round is pending again (see qore_store_bind_retry_continue());
        out of line and cold
    */
    DLLLOCAL void adoptBindRetry(QoreBindRetry& retry);

    //! returns the value of the last round of the retry that the helper holds, which the caller owns (qore#7391)
    DLLLOCAL QoreValue takeBindRetryValue() {
        assert(cold_flags & BindRetrySet);
        return bind_retry->hasValue() ? bind_retry->takeValue() : QoreValue();
    }

    //! gives the helper the retry of its store, which the store site makes again itself (qore#7391)
    DLLLOCAL void setBindRetry(QoreBindRetry& retry) {
        assert(!(cold_flags & BindRetrySet));
        bind_retry = &retry;
        cold_flags |= BindRetryGiven;
    }

    //! removes the retry given with setBindRetry(), for a helper that outlives it (qore#7391)
    DLLLOCAL void clearBindRetry() {
        assert(!(cold_flags & ColdBindRetryAllocated));
        cold_flags &= ~BindRetryGiven;
    }

    //! returns the retry of the store that this helper makes, or nullptr (qore#7391)
    DLLLOCAL QoreBindRetry* getBindRetry() const {
        return (cold_flags & BindRetrySet) ? bind_retry : nullptr;
    }

    //! resolves the AST lvalue \a exp in this helper with the keys of its path that the store site evaluated first
    /** For a helper that holds no lvalue (made with LValueHelper(ExceptionSink*, bool), or with a constructor given no
        expression): the steps of the path take the keys of \a keys instead of evaluating their key expressions, until
        the root of the path is reached; the path of a reference that the root holds is resolved as for any other use of
        the reference.  The first round of a store and each of its retries resolve the path with the same keys, so that
        the key expressions are evaluated once (see QoreStorePathKeys, qore#7391).

        @return -1 if the lvalue could not be resolved (an exception was raised), 0 if it was
    */
    DLLLOCAL int resolveWithKeys(const QoreValue& exp, const QoreStorePathKeys& keys);

    //! as above, with a runtime configuration
    DLLLOCAL int resolveWithKeys(const QoreValue& exp, RuntimeConfig& rc, const QoreStorePathKeys& keys);

    //! tag for the constructor that only reads the value of a reference
    struct ReadAccess {};

    //! Resolves a reference only to read its value (see ReferenceNode::doEval())
    /** The helper must not be used to change the lvalue: a variable that the reference names directly is resolved
        without the checks for writing it (a read-only import, a trusted module's public variable in a sandboxed
        importer), which still apply to a variable whose element or member the reference names
    */
    DLLLOCAL LValueHelper(const ReferenceNode& ref, RuntimeConfig& rc, ExceptionSink* xsink, ReadAccess);
    //! Resolves a reference only to read its value, without creating a missing value when \a for_remove is true
    /** isWriteProtected() then tells whether the variable that the reference names could have been written
    */
    DLLLOCAL LValueHelper(const ReferenceNode& ref, ExceptionSink* xsink, ReadAccess, bool for_remove);

    DLLLOCAL LValueHelper(ExceptionSink* xsink, bool for_assignment = false);

    //! tag for the constructor that resolves the source of a weak assignment
    struct WeakSourceAccess {};

    //! Resolves the source of a weak assignment, whose container the assignment makes unique (qore#7242)
    /** The path is resolved without creating a missing element, as for remove (for_remove), and an element that does
        not exist, also one at an index beyond the start of a list, leaves the helper without an lvalue and without an
        exception, as an rvalue read of the path gives no value; see setWeakSourceResolution()
    */
    DLLLOCAL LValueHelper(const QoreValue& exp, ExceptionSink* xsink, WeakSourceAccess);

    //! Resolves the lvalue that a reference designates as the source of a weak assignment (see WeakSourceAccess)
    /** For a local with IR storage that holds a reference (qore#7405): a missing element or key is no lvalue, and
        nothing is created, as for the source given as an expression
    */
    DLLLOCAL LValueHelper(const ReferenceNode& ref, ExceptionSink* xsink, WeakSourceAccess);

    //! Pins the list or the hash that the lvalue holds as the target of a weak reference that is taken of it, and marks
    //! it if the path to it passes a value that a process-wide registration or a publication reaches (qore#6948); the
    //! last step of pinWeakSource()
    DLLLOCAL void pinWeakTarget();

    //! Resolves the path that navigatePath() is given as the source of a weak assignment (see WeakSourceAccess)
    DLLLOCAL void setWeakSourceResolution() {
        weak_source_resolution = true;
    }

    //! Notes that the path reached a member of a registered object or a variable that a registered closure captured
    //! (see registered_path, qore#8936)
    DLLLOCAL void noteRegisteredPath() {
        cold_flags |= ColdRegisteredPath;
    }

    //! Takes the lock of lockWeakWrite() for a change of a list or a hash in a member of a registered object that is
    //! made in place, as a change through a weak reference to it is made in a copy of it, which takes that lock only
    /** Called with the write lock of the object held and the lvalue bound to the member, for a removal by code that no
        sandbox governs and for the writes of the scope of the object's own update, which are no registered writes
        (see qore_object_private::checkSharedLValueChangeIntern()).  The lock is taken before the operation reads the
        reference count of a container: a thread that changes the container through a weak reference takes its reference
        to it and copies it in one hold of the lock, so it copies the container as it is before or after the whole
        change.  A container that such a thread holds already when the count is read is copied by the
        operation, which counts that in the container (copyOnWriteNode()): the other change, which was computed from the
        contents before, is refused instead of being made in the container that the member does not hold any more.  So a
        container that is changed in place has no such change pending

        Nothing is done if the process never had a weak reference to a list or a hash: the flag can be read relaxed, as
        a weak reference to a container of the member is made with the object's write lock held, or through another
        weak reference, or before the container is stored in the member
    */
    DLLLOCAL void lockMemberChange() {
        if (qore_weak_ever_pinned.load(std::memory_order_relaxed)) {
            lockMemberChangeIntern();
        }
    }

    //! Notes whether the path reached a public member of an object with the rule of lent objects (see ColdLentPath,
    //! qore#9701); called for the last object that the path reached, if it has any rule for the writes of its members
    DLLLOCAL void setLentPath(bool lent) {
        if (lent) {
            cold_flags |= ColdLentPath;
        } else {
            cold_flags &= ~ColdLentPath;
        }
    }

    //! Returns true if the lvalue is a public member of an object with the rule of lent objects, or in the value of one
    //! (see ColdLentPath, qore#9701)
    /** False if the path went on from such a member to another object without the rule: what is stored there is not in
        the lent object
    */
    DLLLOCAL bool isLentPath() const;

    //! Returns true if a value that is added to the lvalue must first be detached from the containers that a weak
    //! reference designates (see detachRegisteredStore(), qore#8936)
    /** True when the lvalue is on the path of a registered graph (a member of a registered object, a variable that a
        registered closure captured, or a container of one) or of an object with the rule of lent objects (qore#9701):
        a store made there is a store into the graph or the object, whatever the operation (assignment, push, unshift,
        splice, extract, +=). The flags are a cheap test of the helper, so
        that a store outside a registered graph pays nothing more.
    */
    DLLLOCAL bool needsRegisteredDetach() const {
        return (cold_flags & (ColdRegisteredPath | ColdRegisteredWrite | ColdRegisteredCell | ColdWeakRegistered
            | ColdLentPath));
    }

    //! Replaces the value \a v that an operation adds to the registered graph that the lvalue is part of with one that
    //! holds no container that a live weak reference designates (qore#8936)
    /** A container that a weak reference designates is copied, with the containers on the path to it, so that a write
        through the reference, made outside the graph, cannot reach what the graph holds. Does the work of the test
        needsRegisteredDetach() only if a weak reference designates a container in the process at all. The container
        that the lvalue changes is not touched: only the value added to it is.

        @param v the value to add, which the caller owns; replaced by the value to add instead (the reference it held
        is released), or left as it is if the call fails
        @return 0 if \a v can be added, -1 if an exception was raised (nothing was changed, and the entries that the
        path created for the value are removed when the lvalue ends)
    */
    DLLLOCAL int detachRegisteredStore(QoreValue& v);

    //! Marks the list or hash \a v, which a weak assignment to a member of an object with the rule of lent objects
    //! designates, and the ones behind the weak references that it holds (qore#9701)
    /** Nothing is marked for code that does not own the object, as the write is refused when it is checked
    */
    DLLLOCAL int markLentWeakSource(const QoreValue& v);

    //! Calls \a f with a holder whose values are released with the helper's temporaries, after its locks (qore#9701)
    template <typename F>
    DLLLOCAL int holdWeakTargets(F f);

    //! Records that the value that the helper is set to is the value of a local variable (see local_var_lvalue)
    DLLLOCAL void setLocalVariableLValue() {
        local_var_lvalue = val;
    }

    //! Returns the read of the source of a weak assignment that reached a step that an lvalue cannot take, if any
    /** The caller reads it (WeakSourceRead::read()) after the helper is released; see WeakSourceRead (qore#7351)
    */
    DLLLOCAL std::unique_ptr<WeakSourceRead> takeWeakSourceRead() {
        return std::move(weak_source_read);
    }

    //! Reads the source of a weak assignment that navigatePath() stopped at a step that an lvalue cannot take
    /** Returns false if it did not stop there.  Otherwise finishes the helper (see finishForCallback()), which is
        empty afterwards, and reads the rest of the path as the operators read it, in the current Program; \a res is
        the value read, with a weak reference read as its target, as an rvalue weak assignment reads it, or NOTHING
        after an exception (qore#7351).
    */
    DLLLOCAL __attribute__((cold)) bool finishWeakSourceRead(QoreValue& res);

    //! Stops resolving the source of a weak assignment at the current value, which the step given is read from, or
    //! adds the step to the read of a source that stopped before; returns -1 (qore#7351)
    DLLLOCAL __attribute__((cold)) int weakSourceReadStep(const QoreValue& key, bool member,
            bool string_index_char = false, bool negative_offsets = false);

    //! adds the step of a path that navigatePath() is given to the read of the source of a weak assignment, which
    //! stops at the current value if it did not before (see weakSourceReadStep(), qore#7351)
    /** @param step the step
        @param index_value if not null, the value of the step, a dynamic list index, given in place of the step's
        own (see the \a last_index argument of navigatePath())
    */
    DLLLOCAL __attribute__((cold)) void weakSourceReadPathStep(const LVPathStep& step,
            const QoreValue* index_value = nullptr);

    //! returns true if the step with the evaluated \a index from the current value is read as the operator reads it:
    //! a slice (a list of indexes), or an index of a value that is not a list or a hash (qore#7351)
    DLLLOCAL bool weakSourceIndexNeedsRead(const QoreValue& index) const;

    //! returns true if the member \a mem of \a o is read through an lvalue as an rvalue reads it: a member without
    //! accessors that a read takes without memberGate(); the access to the member is checked as for a read
    //! (qore#7351)
    DLLLOCAL static bool weakSourceMemberIsLValue(QoreObject* o, const char* mem);

    //! Finishes the parent lvalue before a callback that can replace or remove it
    /** The caller must first retain the target object. Completes counts, locks, reference Program entries,
        writebacks, scans and deferred releases, then leaves an empty helper. Pending member notifications stay
        with this helper until its original scope ends. The caller must not read the old lvalue afterwards.
        Object mutation does not write its reference back to an external parent member.
    */
    DLLLOCAL void finishForCallback();

    //! Returns how the helper resolves the lvalue (see ReadAccess)
    DLLLOCAL read_access_e getReadAccess() const {
        return read_access;
    }

    //! Returns true if the caller needs isWriteProtected()
    DLLLOCAL bool tracksWriteProtection() const {
        return track_write_protection;
    }

    //! Records that the variable read could not have been written (see ReadAccess)
    DLLLOCAL void setWriteProtected() {
        assert(read_access == RA_VAR);
        write_protected = true;
    }

    //! Records that the variable whose element or member a reference names may not be written
    /** The containers in the variable (hashes and lists) are then resolved without being changed: a missing element
        is not created, so that the lvalue does not exist and reads as no value, and a shared container is not
        copied.  An object in the variable ends it: the object's members are resolved as for any other reference.
        isWriteProtected() is then true.
    */
    DLLLOCAL void setReadOnlyResolution() {
        assert(read_access == RA_ELEMENT);
        read_only_resolution = true;
        write_protected = true;
    }

    //! Returns true if the variable read through a reference could not have been written through it
    DLLLOCAL bool isWriteProtected() const {
        return write_protected;
    }

    //! Returns true if the value of a reference is only read: the path is resolved without changing anything
    DLLLOCAL bool isReadValueOnly() const {
        return read_value_only;
    }

    //! a helper is never moved: its locks, its entries in tables and its view of a container belong to its address
    DLLLOCAL LValueHelper(LValueHelper&& o) = delete;

    // to scan objects after initialization
    DLLLOCAL LValueHelper(QoreObject& obj, ExceptionSink* xsink);
    //! Scan an already pinned object after unlocked native callbacks, without reading its member counts
    struct ObjectScan {};
    DLLLOCAL LValueHelper(QoreObject& self, ExceptionSink* xsink, ObjectScan);

    DLLLOCAL ~LValueHelper();

    //! resolves the lvalue of a reference to read or assign it
    /** Its callers store or change a value through a reference: QoreTypeSafeReferenceHelper::set(),
        qore_add_assign_through_reference() and the retries of a store (qore#7391).  A path for delete or remove is
        resolved by the constructors that take for_remove or WeakSourceAccess, navigatePath() and
        QoreTypeSafeReferenceHelper::moveToHashObjKey(), which set up the removal path that the typed container rules
        need (startRemovalPath(), qore#6435), so this takes no for_remove (qore#6630).
    */
    DLLLOCAL int set(const ReferenceNode& ref);

    DLLLOCAL void setClosure(RObject* c) {
        robj = c;
    }

    //! Suppresses the recursive-reference scan that the destructor would otherwise make
    /** The scan recalculates the recursive-reference (cycle) set for the RObject holding the lvalue, and its cost
        is proportional to the size of the object graph reachable from the lvalue.  It is required whenever the set
        of objects reachable from the lvalue may have changed.

        Call this only when that set is provably unchanged - for example when the value read from the lvalue was
        assigned back to the same lvalue and the resulting value is the identical node.  Suppressing the scan when
        the graph did change can leave a reference cycle undetected (i.e. leaked).
    */
    DLLLOCAL void suppressObjectScan() {
        no_object_scan = true;
    }

    //! true if members were removed from an object and no removed value needs a recursive-reference scan
    /** False if objectRemoved() was not called, as when an exception ended the removal: the object is scanned then
    */
    DLLLOCAL bool objectRemovalNeedsNoScan() const noexcept {
        return removal_object_reported && !removal_object_scan;
    }

    //! Starts removing values from the container held by the lvalue
    /** Call this after navigating to the container and before changing it, including with ensureUnique().

        Removal code holds the container rather than the removed value, so the value tested before and after the
        operation is the container, which needs a recursive-reference scan whenever it holds any object.  The
        destructor therefore skips the scan if the removal cannot have changed the set of objects reachable from
        the lvalue: the lvalue still holds the same container node, and the container lost no value that needs a
        scan.  A list or hash shows the latter with its scan count, which only the lvalue lock holder can change.
        An object's scan count can be changed by other threads, so object removals report it with
        objectRemoved().

        Further calls keep the state recorded by the first one, so a helper can remove values more than once.
    */
    DLLLOCAL void startContainerRemoval();

    //! Keeps the recursive-reference scan for the rest of this helper's life, even after a removal
    /** Call this when the helper hands out the value for changes it cannot see, or changes it other than by
        removing values, since a removal can then no longer show that the reachable objects are unchanged.
    */
    DLLLOCAL void disableRemovalScanSkip() {
        removal_no_skip = true;
    }

    //! Reports that members were removed from the object held by the lvalue
    /** @param obj the object the members were removed from
        @param scan_value_removed true if any removed value needs a recursive-reference scan

        The lvalue path does not have to pass through an object: \c "remove h.x.a" navigates to the container
        \c h.x, which is the object itself as the value of a hash key, so nothing on the path is an RObject and
        the destructor would have no root for the scan.  Removing a reference from an object can break a cycle,
        and without the scan the object's recursive set keeps describing a graph that no longer exists: the
        references it counts as internal are gone, and the next dereference of a member can collect the set
        although its objects are still referenced from outside it.  The object a value was removed from is
        therefore the scan root when the path supplies none.

        When the path does supply a root, the scan made from it enters the object and repairs its set, unless that
        scan is deferred because the root has real references: a method's \c self, or a closure-bound variable
        that its frame still holds.  A deferred scan is made from the root when its last real reference is
        released, which is too late for the set the removal changed: a dereference of one of its members in the
        meantime reads the references the set still counts as internal and collects objects that are referenced
        from outside it.  Such an object is therefore recorded in \a removal_objects, and the destructor scans
        from it when the scan of the root was deferred.
    */
    //! Records the objects in a value that this write removed, which the write still holds while it scans
    /** A removal scan leaves the objects it took out behind as members of the replaced recursive set that it did
        not reach; the write's own release of them is the dereference that follows, so its scan does not recheck
        them as orphans (see RSetHelper::commit()).  Objects directly in the value, or in lists and hashes it holds,
        are recorded; the value must stay referenced until the scan is over.
    */
    DLLLOCAL void removedValue(const QoreValue& v);

private:
    //! removedValue() for a value at the given nesting depth below the removed value
    DLLLOCAL void removedValueIntern(const QoreValue& v, unsigned depth);

    //! returns the list or hash \a n of a removed value, or a copy of it if weak references designate it
    /** Another thread can remove values from such a container through a weak reference (qore#9670): the copy is saved
        until the helper ends (saveTemp()), as the objects removed are borrowed until they are scanned
    */
    DLLLOCAL const AbstractQoreNode* removedContainerContents(const AbstractQoreNode* n);

    //! removedValue() for a deeply nested list or hash, with a work stack instead of recursion (qore#6117)
    DLLLOCAL void removedValueWithoutRecursion(const QoreValue& v);

public:
    //! Records the objects in the value that a removal took into the given lvalue storage
    /** Only a node held by the storage can be or contain an object; a scalar held inline is not read, as
        QoreLValue::getValue() boxes a large integer or a special float in a new node that the caller must release
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void removedValue(const QoreLValueGeneric& v) {
        removedValue(QoreValue(static_cast<const AbstractQoreNode*>(v.getInternalNode())));
    }

    DLLLOCAL void objectRemoved(RObject& obj, bool scan_value_removed) {
        removal_object_reported = true;
        if (scan_value_removed) {
            removal_object_scan = true;
            if (!robj) {
                robj = &obj;
            } else if (&obj != robj
                && std::find(removal_objects.begin(), removal_objects.end(), &obj) == removal_objects.end()) {
                // the object stays allocated until the destructor has scanned from it; the reference is taken
                // only once the entry that releases it is recorded
                removal_objects.push_back(&obj);
                obj.tRef();
            }
        }
    }

    //! prepares delete or remove of element \a ind of \a l, the value of the lvalue (its own copy), which assign
    //! NOTHING to it
    /** A list whose element type does not take NOTHING (ex: list<int>) cannot hold NOTHING: the list is widened to the
        or-nothing element type (list<*int>) if the declared type of the lvalue holding it allows it (no type, auto,
        any, list, list<auto>, list<*int>), and RUNTIME-TYPE-ERROR is raised if it requires elements that are not
        NOTHING (list<int>, softlist<int>).  A list held in a list or a hash of the path (not an object member or a
        hashdecl member), whose type comes from the value, is decided by the declared type of the lvalue holding the
        outermost such container, and the containers are retyped for the widened list (qore#6435).  A list reached
        through a weak reference that the lvalue holds (\a weak) is shared with its owners and keeps its type:
        RUNTIME-TYPE-ERROR is raised for it (qore#7306).

        @return -1 if an exception was raised, 0 if not

        @note defined inline in Variable.cpp, so only usable there
    */
    DLLLOCAL inline int prepareListElementRemoval(QoreListNode& l, size_t ind, bool for_del, bool weak);

    //! records a hash key created while navigating to the lvalue target
    DLLLOCAL void trackVivifiedKey(qore_hash_private* h, const char* key);

    //! prepareListElementRemoval() for a list whose element type does not take NOTHING
    DLLLOCAL int prepareTypedListElementRemoval(qore_list_private& l, size_t ind, bool for_del, bool weak);

    //! records the size a list had before it was extended while navigating to the lvalue target
    DLLLOCAL void trackVivifiedListSize(qore_list_private* l, size_t size);

    //! records that the current lvalue slot received a container created while navigating to the target
    DLLLOCAL void trackVivifiedContainer();

    //! removes every entry created while navigating to an lvalue whose assignment was rejected
    /** the removed values are saved and dereferenced when the lvalue locks are released
    */
    DLLLOCAL void rollbackVivification();

    //! sets qore_weak_behind_opaque if the operation left a pinned list or hash in an lvalue behind an opaque reference
    /** Called when the helper ends, for every operation (an assignment, push, unshift, splice, +=), before the
        lvalue's locks are released and before the write of a registered graph is committed.  It looks at the whole
        value of the lvalue, as it does not know what the operation stored, and at no more than BehindOpaqueEntries
        entries, so that adding many values to a container one by one does not take time quadratic in their number.
    */
    DLLLOCAL void noteBehindOpaque() noexcept {
        if (path_has_opaque_step && (val || qv) && !unchanged_lvalue) [[unlikely]] {
            noteBehindOpaqueIntern();
        }
    }

    //! noteBehindOpaque() for an lvalue behind an opaque reference
    DLLLOCAL QORE_INTERN_NOINLINE void noteBehindOpaqueIntern() noexcept;

    //! the most entries of containers that noteBehindOpaque() looks at
    static constexpr size_t BehindOpaqueEntries = 1000;

    //! adds a list or a hash of the path to ocvec, with whether it was reached through a weak reference (\a shared,
    //! qore#7321); for delete or remove (\a for_remove), with the declared type of the lvalue holding it, the type of a
    //! reference naming it and whether its members have declared types; see prepareTypedListElementRemoval()
    //! (qore#6435)
    template <typename T>
    DLLLOCAL void pushPathContainer(const T* c, bool shared, bool for_remove) {
        static_assert(std::is_same<T, QoreListNode>::value || std::is_same<T, QoreHashNode>::value,
            "the path containers are lists and hashes");
        ocvec.emplace_back(c);
        ocvec.back().shared = shared;
        if (shared) {
            path_has_weak_step = true;
        }
        if (for_remove) {
            setPathInfo(containerHasDeclaredMembers(c), shared);
        }
    }

    //! writes the changes of the counts of the containers of a path with a weak step to the containers holding them
    /** each edge from a holder to a container that it holds strongly is written once, from the bottom up, except the
        edge from the last container to the lvalue's value \a leaf, whose change was written already (qore#7321)
    */
    DLLLOCAL void writeWeakPathChanges(const AbstractQoreNode* leaf);

    //! returns true if the entry \a c of ocvec stands for the edge from ocvec[c - 1] that writeWeakPathChanges()
    //! writes: not a weak step, not the edge to the lvalue's value \a leaf, and the first entry of the edge
    DLLLOCAL bool weakPathEdge(size_t c, const AbstractQoreNode* leaf) const;

    //! sets the path information of the container added last to ocvec on a path resolved for delete or remove
    DLLLOCAL void setPathInfo(bool declared_members, bool shared);

    //! sets up the reference types of a path resolved for delete or remove (qore#6435)
    DLLLOCAL void startRemovalPath() {
        ref_list_type = nullptr;
        ref_decl_type = nullptr;
#ifdef DEBUG
        removal_path = true;
#endif
    }

    //! handles the entries created by navigation when the helper is destroyed; see ~LValueHelper()
    DLLLOCAL void finishVivified();

    //! keeps a value that a list operator (shift, pop, splice, extract) took out of the lvalue's list, when the
    //! helper reached the list through a weak reference: the helper holds a reference to it, and its objects are
    //! scanned when the helper is destroyed (scanWeakContainerRemovals(), qore#7373)
    DLLLOCAL void removedValueThroughWeak(const QoreValue& v) {
        if (cold_flags & ColdHoldsWeakLocks) [[unlikely]] {
            keepRemovedThroughWeak(v);
        }
    }

    //! removedValueThroughWeak() for a helper that holds weak locks; raises no exception
    DLLLOCAL __attribute__((cold)) void keepRemovedThroughWeak(const QoreValue& v) noexcept;

    //! scans the objects of the values removed or replaced in a list or a hash reached through a weak reference,
    //! whose holders are not known, so that the helper has no object to scan from (qore#7373)
    DLLLOCAL void scanWeakContainerRemovals();

    //! returns true if the hash is a hashdecl hash, whose members have declared types
    DLLLOCAL static bool containerHasDeclaredMembers(const QoreHashNode* h);
    //! returns false: the elements of a list have the list's element type
    DLLLOCAL static bool containerHasDeclaredMembers(const QoreListNode*) {
        return false;
    }

    //! called when the path crosses an object: the containers before it are no longer part of the chain
    DLLLOCAL void clearPathContainers() {
        ocvec.clear();
        path_has_weak_step = false;
        // the walks that qore_weak_behind_opaque is for do not enter an object
        path_has_opaque_step = false;
        ref_list_type = nullptr;
        ref_decl_type = nullptr;
    }

    //! records the declared type of a reference that was resolved on the path and names the current value (qore#6435)
    DLLLOCAL void noteReferenceType(const QoreTypeInfo* ti);

    //! A list hole, unresolved union or failed creation must not outlive the operation.
    DLLLOCAL inline bool incompleteVivification() const;

    //! Enters the Program of a reference that the lvalue is reached through until the lvalue has been used
    /** The Program's teardown waits until the helper is destroyed, so that it cannot release the variable while the
        lvalue is used: the Program was only kept while the reference was resolved, and its teardown released a
        variable that another thread was assigning through a reference.  The Programs are left in the destructor once
        the lvalue's locks are released, before the values that the write replaced are released.

        @return 0 for OK, -1 if the reference's Program is being deleted or has been (PROGRAM-ERROR raised)
    */
    DLLLOCAL int keepReferenceProgram(const lvalue_ref& r);

    //! Takes over the entry into the Program of a reference that a RuntimeReferenceHelper resolved the lvalue with
    /** The RuntimeReferenceHelper that resolved the lvalue entered the reference's Program with its context, which it
        leaves when it is destroyed, before the lvalue is used: the entry is handed over to this helper
        (RuntimeReferenceHelperBase::takeProgramEntry()), which leaves the Program when the lvalue has been used (see
        keepReferenceProgram()).  The Program is entered once: entering it again before the RuntimeReferenceHelper was
        created made 4 threads using references held by local variables 66 to 88% slower.

        @param e the entry, with no Program if the RuntimeReferenceHelper did not enter one (the reference's Program
        was the current Program)
    */
    DLLLOCAL void adoptReferenceProgram(const QoreReferenceProgramEntry& e) {
        if (e.pgm) {
            ref_pgms.add(e);
        }
    }

    //! Saves a value that the caller gives to the helper to release after the locks (a transfer, qore#8081)
    /** The helper owns the value from the call on: room is made in tvec first, and if it cannot be made
        (std::bad_alloc), the value is kept in pending_release, which the destructor releases after the locks, and the
        exception is passed on.  A caller that detaches the value from a holder or changes a slot to get it makes room
        first with reserveTemp(), while the old owner still holds it, so that a failure changes nothing; a value that
        its holder keeps until the save succeeded is saved with saveTempKept()
    */
    DLLLOCAL void saveTemp(QoreValue n);

    //! Saves a value that its holder keeps until the save succeeded, such as the value still installed in its slot,
    //! which the caller overwrites after the save (qore#8081)
    /** Room is made in tvec first: if it cannot be made (std::bad_alloc), nothing changes, the holder keeps the value,
        and the exception is passed on
    */
    DLLLOCAL void saveTempKept(const QoreValue& n);

    //! Saves the value of a registered write's copy or slot, which owns a reference to it, and leaves no value in \a n
    /** As saveTemp(), but for the release paths of a write, whose value may already be marked as registered.  An inline
        enum value holds no node, but a reference to its declaration, which is released here: that runs no Qore code
        (qore#9804)
    */
    DLLLOCAL void saveReplaced(QoreValue& n) {
        if (AbstractQoreNode* node = n.takeIfNode()) {
            tvec.push_back(node);
        }
    }

    //! Makes room in tvec for \a n more saves (qore#8081)
    /** Called before a value is detached from its holder or a slot is changed for a save: a failure (std::bad_alloc)
        changes nothing; no allocation when there is room, and otherwise the one that the save would have made
    */
    DLLLOCAL void reserveTemp(size_t n = 1) {
        if (tvec.capacity() - tvec.size() < n) [[unlikely]] {
            growTemps(n);
        }
    }

    //! Grows tvec for \a n more saves; std::bad_alloc if it cannot (see reserveTemp()); out of line and cold
    DLLLOCAL void growTemps(size_t n);

    //! Keeps the value that an operation of the helper owns and has not stored when it fails for lack of memory
    //! (std::bad_alloc), to release after the locks (qore#8081)
    DLLLOCAL void keepFailedInput(QoreValue& n) noexcept;

    //! Keeps \a n (see keepFailedInput()) and passes on the std::bad_alloc that is being handled; called from a
    //! handler only, out of line and cold
    DLLLOCAL int failAllocationKeepingInput(QoreValue& n, const char* context);

    //! Makes room in tvec for one more save, as reserveTemp() does, keeping \a n, which the caller owns and has not
    //! stored, if it cannot (qore#8081); \a n is given by value, so that the caller's value stays in registers
    DLLLOCAL void reserveTempKeeping(QoreValue n) {
        if (tvec.capacity() == tvec.size()) [[unlikely]] {
            growTempsKeeping(n);
        }
    }

    //! Grows tvec for one more save; keeps \a n and passes on the std::bad_alloc if it cannot; out of line and cold
    DLLLOCAL void growTempsKeeping(QoreValue n);

    //! Keeps a value of the helper that tvec could not take in pending_release (see saveTemp())
    DLLLOCAL void keepPendingRelease(AbstractQoreNode* n) noexcept;

    //! Takes over a list of values to release after the locks, without an allocation (qore#8081): the values of a
    //! merge's SafeDerefHelper when tvec cannot take them
    DLLLOCAL void adoptPendingValues(arg_vec_t* values) noexcept;

    //! Calls \a f with each value that the helper keeps for lack of memory (pending_release, pending_values)
    template <typename F>
    DLLLOCAL void forEachPending(F f) const {
        assert(hasPending());
        for (AbstractQoreNode* n : pending_release) {
            if (n) {
                f(n);
            }
        }
        if (pending_values) [[unlikely]] {
            for (const QoreValue& v : *pending_values) {
                if (v.hasNode()) {
                    f(const_cast<AbstractQoreNode*>(v.getInternalNode()));
                }
            }
        }
    }

    //! true if the helper keeps a value for lack of memory
    DLLLOCAL bool hasPending() const {
        // the flag alone tells only that releasePending() is to be called (see ownDeferredReleases())
        return (cold_flags & ColdPendingRelease) && (pending_release[0] || pending_release[1] || pending_values);
    }

    //! Releases the values kept for lack of memory, after the locks (see ColdPendingRelease); out of line and cold
    DLLLOCAL void releasePending();

    //! Makes the storage of the values kept for lack of memory valid (see ColdPendingRelease)
    DLLLOCAL void initPending() noexcept {
        if (!(cold_flags & ColdPendingRelease)) {
            pending_release[0] = nullptr;
            pending_release[1] = nullptr;
            pending_values = nullptr;
            cold_flags |= ColdPendingRelease;
        }
    }

    //! Raises SANDBOX-REGISTRATION-ERROR and returns -1 if the lvalue is a governed write of a member of a registered
    //! object whose path would write through a weak container reference (qore#7882)
    DLLLOCAL __attribute__((cold)) int refuseRegisteredWeakWrite();

    //! Keeps a reference to the container that a write of code that no sandbox governs changes in place through a weak
    //! container reference of a variable that a registered closure captured, so that its walk marks it (qore#7937);
    //! returns -1 and raises an exception if the reference cannot be kept
    DLLLOCAL __attribute__((cold)) int recordCellWeakTarget(AbstractQoreNode* container);

    //! Returns the list of the weak reference that the lvalue holds, with a reference that the helper holds until it
    //! is destroyed, or a new empty list that cannot be changed if the list was freed (qore#7198), or nullptr if the
    //! write is refused (refuseRegisteredWeakWrite(); an exception was raised)
    DLLLOCAL __attribute__((cold)) QoreListNode* lockWeakList();

    //! keeps the reference \a n that lockWeakList() or lockWeakHash() took until the helper releases its temporaries
    DLLLOCAL void holdWeakLock(AbstractQoreNode* n);

    //! lockMemberChange() once the process has had a weak reference to a list or a hash
    DLLLOCAL __attribute__((cold)) void lockMemberChangeIntern();

    //! returns true if the helper holds the lock for lockMemberChange()
    DLLLOCAL __attribute__((cold)) bool changesMember() const noexcept;

    //! takes the lock that serializes the changes of lists and hashes that are made through weak references
    //! (qore#9641), after the lock of the lvalue that holds the weak reference, which the helper holds; not taken for a
    //! container of a registered graph that is changed through a weak reference (see weakRegisteredTarget()), whose
    //! changes are not serialized (qore#9670), but for one that its owner changes in place (lockMemberChange())
    /** The container has no lock of its own, and each weak reference is held by an lvalue with a lock of its own, so
        without it two threads changing the container through two weak references change it at once.  There is one lock
        for all such containers, which is recursive: a path that goes on from one of them to another one holds it
        already (qore#9670).  It is released before the helper releases or replaces the lock of its lvalue
        (releaseWeakWrite()), with no code of the change running.
    */
    DLLLOCAL __attribute__((cold)) void lockWeakWrite();

    //! releases the lock of lockWeakWrite(), if the helper holds it
    DLLLOCAL void releaseWeakWrite() noexcept {
        if (cold_flags & ColdWeakWriteLocked) [[unlikely]] {
            releaseWeakWriteLocked();
        }
    }

    //! releases the lock of lockWeakWrite(), which the helper holds
    DLLLOCAL __attribute__((cold)) void releaseWeakWriteLocked() noexcept;

    //! the releases handed over to the end of that lock (qore_weak_defer_release()) are made by releasePending(), after
    //! the locks of the lvalue, or by the outermost helper of the thread that called this
    DLLLOCAL __attribute__((cold)) void ownDeferredReleases() noexcept;

    //! releases what a constructor that ends with a C++ exception (std::bad_alloc) holds, as no destructor runs then:
    //! the lock of lockWeakWrite(), before the lock of the lvalue, and the Programs of the references of the path
    DLLLOCAL __attribute__((cold)) void constructionFailed() noexcept;

    //! releases the lock of lockWeakWrite(), if the helper holds it, before the thread waits for another lock in the
    //! destructor of the helper, after the operation (markRegisteredWrite(), markRegisteredCellWrite())
    /** An lvalue in a container that is changed through a weak reference, and the containers of its path, can be
        changed or freed by another thread from here on: what the destructor does with them is done first, and they are
        not read again
    */
    DLLLOCAL __attribute__((cold)) void leaveWeakWriteForWait();

    //! writes the lvalue of an element of a buffer to the buffer
    DLLLOCAL void writeBufferElement();

    //! writes the change of the object count of the lvalue's value to the containers of its path
    /** @param obj_chg set to true if a value that needs a scan for recursive references was added or removed
    */
    DLLLOCAL void writeObjectCounts(bool& obj_chg);

    //! true if the helper designates the container of the lvalue's weak reference (see viewWeakContainer())
    DLLLOCAL bool viewsWeakContainer() const noexcept {
        return weak_target_view;
    }

    //! true if the helper holds the lock of lockWeakWrite()
    DLLLOCAL bool holdsWeakWrite() const noexcept {
        return cold_flags & ColdWeakWriteLocked;
    }

    //! true if the helper holds a lock with which the lock of an object is not taken (qore#9641, qore#9672)
    /** That is the lock of the changes through weak references, or the lock of the object or the variable that holds
        the lvalue: a thread that waits for the lock of an object with one of them held can wait for a thread that
        waits for that one.
    */
    DLLLOCAL bool holdsAnyLock() const noexcept;

    //! releases the locks of lockWeakWrite(), which the helper holds, and uses nothing in their containers any more
    /** The containers can then be changed by another thread, which can move or free the storage that the helper
        designates and the containers on its path.  The helper keeps the value that it designates with its temporaries,
        designates its own copy of it, and forgets the containers of the path.
    */
    DLLLOCAL __attribute__((cold)) void leaveWeakContainer();

    //! as leaveWeakContainer(), for a path that goes on to the lvalue of \a ref, a reference that the container holds
    DLLLOCAL __attribute__((cold)) void leaveWeakContainerForReference(const ReferenceNode* ref);

    //! releases the lock of lockWeakWrite(), if the helper holds it, for an operation that locks the object \a o
    /** \a o is the object that the lvalue holds, or that the weak reference that it holds designates.  The order of the
        locks is that of an object first and of the changes through weak references after it, so the operation takes the
        object's lock with the other one released (qore#9641), and the helper uses nothing in the container that holds
        the object from here on (leaveWeakContainer()); the lvalue keeps its value (leaveUnchangedLValue()), so the
        object counts of the containers of the path do not change.

        The object is kept until the helper releases its temporaries, which finishForCallback() does: an operation that
        calls it takes a reference of its own first.
    */
    DLLLOCAL void releaseWeakWriteForObject(QoreObject* o) {
        if (cold_flags & ColdWeakWriteLocked) [[unlikely]] {
            releaseWeakWriteForObjectIntern(o);
        }
    }

    //! as releaseWeakWriteForObject(), for a helper that holds the lock
    DLLLOCAL __attribute__((cold)) void releaseWeakWriteForObjectIntern(QoreObject* o);

    //! Makes the list or hash that the lvalue holds unique and pins it as the target of a weak reference (qore#7318); if
    //! the path reached it through a registered member or captured variable, or through a list or hash of a registered
    //! graph, it is marked as part of a registered graph, so that a write through the weak reference applies the rule
    //! of its owner (qore#8936)
    /** The caller makes sure that the lvalue holds a list or a hash.  A container that weak references made from a
        variable that held it alone designate continuously is designated as it is, also if readers hold it (qore#9615).

        @return the count of the container's weak references that is held for the weak reference that the caller
        makes of it (see QoreWeakSourceHold); the caller makes the weak reference before it is released, while the
        helper is alive
    */
    [[nodiscard]] DLLLOCAL QoreWeakSourceHold pinWeakSource();

    //! Returns the hash of the weak reference that the lvalue holds, as lockWeakList() returns a list (nullptr if the
    //! write is refused)
    DLLLOCAL __attribute__((cold)) QoreHashNode* lockWeakHash();

    //! Refuses code that a sandbox governs a change through a weak reference of a list or a hash that a process-wide
    //! registration or a publication reaches; returns -1 if refused (the exception is raised) (qore#6948)
    DLLLOCAL __attribute__((cold)) int refuseRegisteredWeakTarget(const AbstractQoreNode* container);

    //! Marks the lvalue's storage as unchanged by the operation (qore#7297, qore#7402)
    /** For an operation that changes the container that the weak reference held by the lvalue designates, after
        lockWeakList() or lockWeakHash(): the lvalue keeps the weak reference, so the helper does not read the
        storage again when it is destroyed (it can be an entry of the container that the operation changes, which a
        change can move, such as a list that it grows, and a removal can free or move), and its scan state is
        unchanged; the changes of the object counts of the containers on the lvalue's path (which can hold the
        container changed) are still written up the path
    */
    DLLLOCAL void leaveUnchangedLValue() {
        unchanged_lvalue = true;
    }

    //! Makes the helper designate the container that the weak reference held by the lvalue designates (qore#7297)
    /** For an operation that changes the list or the hash that the lvalue holds: if the lvalue holds a weak reference
        to a list or a hash, the helper then designates the container itself, held by the helper while it is changed,
        with its own type, and ensureUnique() leaves it shared; the lvalue keeps the weak reference (see
        leaveUnchangedLValue()).  Has no effect on an lvalue that holds any other value.

        @return 0, or -1 if the container of the weak reference was freed (LIST-ERROR or HASH-ERROR is raised)
    */
    DLLLOCAL int viewWeakContainer();

    //! Returns true if the lvalue holds a list or a weak reference to a list
    DLLLOCAL bool holdsList() const {
        qore_type_t t = getType();
        return t == NT_LIST || t == NT_WEAKREF_LIST;
    }

    //! Returns the list that an operation that changes the lvalue's list changes (qore#7297)
    /** The lvalue's own list, made unique, or the list that the weak reference that the lvalue holds designates,
        which the helper holds while it is changed: the lvalue's storage is then not changed and not read again (see
        leaveUnchangedLValue()), so the caller must not read the lvalue's value after this call

        @return the list, or nullptr if the list of the weak reference was freed (LIST-ERROR is raised)

        @pre holdsList()
    */
    DLLLOCAL QoreListNode* getListForChange();

    //! Returns the hash that an operation that changes the lvalue's hash changes, as getListForChange() a list
    /** @return the hash, or nullptr if the hash of the weak reference was freed (HASH-ERROR is raised)

        @pre the lvalue holds a hash or a weak reference to a hash
    */
    DLLLOCAL QoreHashNode* getHashForChange();

    //! Notes a value that an operation on an unchanged lvalue (see leaveUnchangedLValue()) added to or removed from
    //! the container that it changes: a value that needs a scan for recursive references starts the scan of the
    //! lvalue's object when the helper is destroyed, as a change of the lvalue's value does (qore#7297)
    DLLLOCAL void changedScannedValue(const QoreValue& v) {
        if (unchanged_lvalue && needs_scan(v)) {
            unchanged_lvalue_scan = true;
        }
    }

    //! Saves the value that the lvalue holds, which the caller then overwrites, for release after the locks
    /** The value is released as it is held: a value stored in a container can be held through an opaque reference,
        whose registration with the opaque target registry ends with its reference (see design/dgc.md, "Opaque
        references"); a variable holds its node as an ordinary reference
    */
    DLLLOCAL void saveCurrentValue() {
        // the lvalue holds the value until the caller overwrites it: a save that fails leaves it there (qore#8081)
        if (qv) {
            saveTempKept(*qv);
        } else {
            // the node that the variable holds, if any: a scalar that it stores natively has none (getValue() would
            // return it in a new node that this helper already keeps)
            saveTempKept(val->getInternalNode());
        }
    }

    //! Returns \a node, or a copy of it if a weak reference designates it, for a read with the locks held
    /** Another thread can change such a container in place while its values are read here; the copy is released after
        the locks (qore#9670)
        @param P the private class of the container: qore_list_private or qore_hash_private
    */
    template <typename P, typename T>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE const T* getOperandForRead(const T* node) {
        if (T* copy = P::get(*node)->copyIfDesignated()) [[unlikely]] {
            saveTemp(copy);
            return copy;
        }
        return node;
    }

    //! Replaces \a v, a value inserted into the list that the lvalue holds, by a copy if it is a list that a weak
    //! reference designates (see getOperandForRead())
    DLLLOCAL void readInsertedList(QoreValue& v);

    DLLLOCAL void saveTempRef(QoreValue& n);

    DLLLOCAL int doLValue(const QoreValue& exp, bool for_remove);

    //! resolves an lvalue with \a resolve, the steps of its path taking the keys of \a keys (see resolveWithKeys())
    template <typename F>
    DLLLOCAL int resolveWithKeysIntern(const QoreStorePathKeys& keys, F resolve);

    //! the root hook of resolveWithKeys(): the steps of the path have taken their keys (qore#7391)
    DLLLOCAL static int storePathKeysRootHook(void* arg);

    //! releases the retry that the helper allocated (ColdBindRetryAllocated), after the locks; out of line and cold
    DLLLOCAL void releaseAllocatedBindRetry();

    //! Navigate an lvalue using a structured path (IR-based alternative to AST-based doLValue)
    //! @param steps array of LVPathStep describing the navigation
    //! @param num_steps number of steps in the array
    //! @param for_remove true if navigating for a remove operation
    //! @param remove_root true for the remove or delete of the root variable itself (a path of one step): a global,
    //! thread_local or static class variable holding a reference then gives its own value, as Var::remove() and
    //! StaticClassVarRefNode::remove() do in the AST interpreter, instead of the referenced lvalue
    //! @param last_index if not null, the value of the last step, a dynamic list index, read in place of the
    //! step's own index and value: the shared path of an instruction is read in place (IRLVPath::navigate())
    //! @param initial_assignment true for the defining (declaration-initializer) write of a local or closure variable
    //! root: a read-only local (a typed local \c const) permits this one write, as LocalVar::tryGetLValue() does
    //! (qore#9952); any later write to the root is rejected
    //! @return 0 on success, -1 on error (exception raised in vl.xsink)
    DLLLOCAL int navigatePath(const struct LVPathStep* steps, uint32_t num_steps, bool for_remove,
            bool remove_root = false, const QoreValue* last_index = nullptr, bool initial_assignment = false);

    //! Resolves the lvalue of a reference held by a variable, and keeps its Program entered until the lvalue has been
    //! used (see keepReferenceProgram())
    DLLLOCAL int doLValue(const ReferenceNode* ref, bool for_remove);

    //! Resolves the lvalue of a reference that the caller resolves with a RuntimeReferenceHelper
    /** The helper entered the reference's Program, and the caller hands its entry over (see adoptReferenceProgram())
    */
    DLLLOCAL int doEnteredReferenceLValue(const ReferenceNode* ref, bool for_remove);
    DLLLOCAL int doLValue(const QoreValue& exp, RuntimeConfig& rc, bool for_remove);
    //! see doLValue(const ReferenceNode*, bool)
    DLLLOCAL int doLValue(const ReferenceNode* ref, RuntimeConfig& rc, bool for_remove);

    DLLLOCAL void setAndLock(QoreVarRWLock& rwl);
    DLLLOCAL void set(QoreVarRWLock& rwl);

    DLLLOCAL AutoVLock& getAutoVLock() {
        return vl;
    }

    DLLLOCAL void setTypeInfo(const QoreTypeInfo* ti) {
        //printd(5, "LValueHelper::setTypeInfo() this: %p ti: %s\n", this, QoreTypeInfo::getName(ti));

        typeInfo = ti;
        value_type_source = QLVTS_None;
    }

    //! Records that the current lvalue type is the value type of the given container kind
    /** Called by the complex hash and list element lvalue paths immediately after resetValue(),
        which resets the source to @ref QLVTS_None.
    */
    DLLLOCAL void setValueTypeSource(q_lvalue_vts_e src) {
        value_type_source = src;
    }

    //! The key belongs to the same HashMember as qv and is used only while that member is the target.
    DLLLOCAL void setHashKey(const char* key, const TypedHashDecl* decl) {
        assert(!(cold_flags & ColdBufferElement));
        hash_target = {key, decl};
        value_type_source = decl ? QLVTS_HashDecl : QLVTS_Hash;
    }

    DLLLOCAL q_lvalue_vts_e getValueTypeSource(const char*& name) const {
        if (value_type_source == QLVTS_Hash || value_type_source == QLVTS_HashDecl) {
            name = hash_target.key;
        }
        return value_type_source;
    }

    DLLLOCAL void setValue(QoreLValueGeneric& nv, const QoreTypeInfo* ti = nullptr) {
        //printd(5, "LValueHelper::setValue() this: %p nv: %s ti: %s\n", this, nv.getFixedTypeName(),
        //    QoreTypeInfo::getName(ti));
        assert(!val);
        assert(!qv);
        val = &nv;

        before = nv.assigned && nv.type == QV_Node ? needs_scan(nv.v.n) : false;

        typeInfo = ti;
        value_type_source = QLVTS_None;
    }

    //! needs_scan(const QoreValue&) with no call for a value that holds no node, as the lvalues of members are bound
    //! with it (qore#7882): an opaque reference is not scanned, and an enum is tested by its member's value
    DLLLOCAL static QORE_INTERN_ALWAYS_INLINE bool valueNeedsScan(const QoreValue& v) {
        return v.isPointer()
            ? !v.isOpaque() && needs_scan(v.getPtr())
            : v.isEnum() && needs_scan(v);
    }

    DLLLOCAL void setValue(QoreValue& nqv, const QoreTypeInfo* ti = nullptr) {
        //printd(5, "LValueHelper::setValue() this: %p nqv: %s ti: %s\n", this, nqv.getFullTypeName(),
        //    QoreTypeInfo::getName(ti));

        assert(!val);
        assert(!qv);
        qv = &nqv;

        before = valueNeedsScan(nqv);

        typeInfo = ti;
        value_type_source = QLVTS_None;
    }

    DLLLOCAL void resetValue(QoreLValueGeneric& nv, const QoreTypeInfo* ti = nullptr) {
        //printd(5, "LValueHelper::resetValue() this: %p new val: %p ti: %s\n", this, &nv, QoreTypeInfo::getName(ti));

        if (qv) {
            qv = nullptr;
        } else {
            assert(val);
        }
        val = &nv;

        before = nv.assigned && nv.type == QV_Node ? needs_scan(nv.v.n) : false;

        typeInfo = ti;
        value_type_source = QLVTS_None;
    }

    DLLLOCAL void resetValue(QoreValue& nqv, const QoreTypeInfo* ti = nullptr) {
        //printd(5, "LValueHelper::resetValue() this: %p nqv: %s ti: %s\n", this, nqv.getFullTypeName(),
        //    QoreTypeInfo::getName(ti));
        if (val) {
            val = nullptr;
        } else {
            assert(qv);
        }
        qv = &nqv;

        before = valueNeedsScan(nqv);

        typeInfo = ti;
        value_type_source = QLVTS_None;
    }

    DLLLOCAL void clearPtr() {
        if (val) {
            val = nullptr;
        } else if (qv) {
            qv = nullptr;
        }
        typeInfo = nullptr;
        value_type_source = QLVTS_None;
        before = false;
    }

    DLLLOCAL operator bool() const {
        return val || qv;
    }

    DLLLOCAL bool isOptimized() const {
        return val && val->optimized();
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }

    //! Returns the type that the lvalue has once push or unshift has assigned it an empty list, and changes nothing
    /** The type of the lvalue, or, if it is the first value of a new container of a union, the one of the alternative
        that the assignment selects (selectUnionContainer()); "auto" if none takes a list: the assignment raises the
        exception then.  Its elements are looked at before the list is made (qore#9672).
    */
    DLLLOCAL const QoreTypeInfo* getNewListTypeInfo() const;

    //! Returns true if the assignment of the lvalue's first value selects the alternative of a union
    /** The type of the lvalue is not known before (getTypeInfo() returns "auto"), so an operation that assigns the
        value itself enables the retry of the store first: the assignment can have to read an iterator, for which the
        locks are released (qore#9672).
    */
    DLLLOCAL bool selectsUnionContainer() const {
        return cold_flags & ColdUnionChoice;
    }

    DLLLOCAL qore_type_t getType() const {
        assert(!weak_object_view || (!val && qv == &weak_view));
        return val ? val->getType() : qv->getType();
    }

    DLLLOCAL const ReferenceNode* getReference() const {
        if (val) {
            return val->getReference();
        }
        assert(qv);
        return qv->getType() == NT_REFERENCE ? qv->get<const ReferenceNode>() : nullptr;
    }

    //! returns the value of the lvalue, which stays valid while this helper exists
    /** A scalar that the lvalue stores natively and that a value holds in a node (an integer outside the inline range
        or a special float) is returned in a new node, which this helper keeps and releases with its other temporary
        values (qore#6094); the value is therefore never the caller's own, and a caller that keeps it takes its own
        reference.  Each call makes and keeps a new node for such a value until the helper is destroyed, so a caller
        that needs the value more than once reads it once
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE const QoreValue getValue() const {
        return getValueIntern();
    }

    //! returns the value of the lvalue, which stays valid while this helper exists; see getValue() const
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue getValue() {
        return getValueIntern();
    }

    DLLLOCAL AbstractQoreNode* getNodeValue() {
        assert((val && val->getInternalNode()) || (qv && qv->getInternalNode()));
        return val ? val->getInternalNode() : qv->getInternalNode();
    }

    //! returns the node stored in the lvalue, or nullptr if it holds none
    /** unlike getValue(), this never creates a node: getValue() returns a natively stored large int or special float
        in a new node, which this helper keeps until it is destroyed
    */
    DLLLOCAL const AbstractQoreNode* getInternalNode() const {
        return val ? val->getInternalNode() : qv->getInternalNode();
    }

    DLLLOCAL const char* getTypeName() const {
        return val ? val->getTypeName() : qv->getTypeName();
    }

    DLLLOCAL bool checkType(const qore_type_t t) const {
        return getType() == t;
    }

    DLLLOCAL bool isNothing() const {
        return checkType(NT_NOTHING);
    }

    DLLLOCAL void setObjectContext(qore_object_private* obj);

    DLLLOCAL QoreValue getReferencedValue() const;

    //! Raises RUNTIME-TYPE-ERROR for a value that the operation \a desc would give the lvalue, which its type refuses
    /** For an operation that leaves the lvalue unchanged instead of making a value that its type refuses (ex: += on a
        string enum lvalue with no value, qore#6195); only call if the lvalue's type refuses \a n

        @param desc the description of the operation
        @param n a value of the type that the operation would make (only its type is used)

        @return -1 (an exception has been raised)
    */
    DLLLOCAL int refuseValue(const char* desc, const QoreValue& n);

    //! Marks an in-place operation on this lvalue as rejected after raising an exception so ~LValueHelper() rolls back
    //! any vivified path (e.g. a rejected += on a missing typed container key, qore#10455)
    DLLLOCAL void markWriteRejected() {
        write_rejected = true;
    }

    //! Makes the value of the lvalue unique, so that it can be modified in place
    /** Only call if there is a reference-counted AbstractQoreNode value in place.

        An enum value is replaced with an owned copy of its base value; for an operation that modifies a string or a
        number in place, which leaves a plain value of the enum's base type, use ensureUnique(const char*), which
        checks that the lvalue's type accepts it.  A container is never an enum value.
    */
    // FIXME: port operators to LValueHelper instead and remove this function
    DLLLOCAL void ensureUnique() {
        ensureUniqueImpl<false>(nullptr);
    }

    //! Makes the value of the lvalue unique for an operation that modifies a string or a number in place
    /** As ensureUnique(), but an enum value is replaced with its base value only if the lvalue's type accepts a
        plain value of the enum's base type, which the operation leaves: if it does not (an enum type),
        RUNTIME-TYPE-ERROR is raised with \a desc, and the lvalue is left unchanged (qore#6195).

        @param desc the description of the operation (ex: \c "<trim operator>")

        @return -1 if the lvalue's type refused the copy of an enum value and an exception was raised, 0 if not
    */
    DLLLOCAL int ensureUnique(const char* desc) {
        assert(desc);
        return ensureUniqueImpl<true>(desc);
    }

    DLLLOCAL int64 getAsBigInt() const;
    DLLLOCAL bool getAsBool() const;
    DLLLOCAL double getAsFloat() const;

    DLLLOCAL int64 plusEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 minusEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 multiplyEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 divideEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 orEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 andEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 xorEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 modulaEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 shiftLeftEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 shiftRightEqualsBigInt(int64 v, const char* desc = "<lvalue>");
    DLLLOCAL int64 preIncrementBigInt(const char* desc = "<lvalue>");
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE int64 preIncrementBigIntInline(const char* desc) {
        if (intResultNeedsConversion()) {
            return storeIntResult(qore_int_add(getAsBigInt(), 1), desc);
        }
        if (val) {
            if (makeIntVal(desc)) {
                return 0;
            }
            return val->preIncrementBigInt();
        }
        if (makeIntQv(desc)) {
            return 0;
        }
        // computed from the old value, as in postIncrementBigInt(): the compiler keeps one register less than for a new
        // value that is both stored and returned
        int64 oldVal = qv->getAsBigInt();
        // the value stays in the slot until it is overwritten (qore#8081)
        saveTempKept(*qv);
        int64 newVal = qore_int_add(oldVal, 1);
        qv->set(newVal);
        return newVal;
    }
    DLLLOCAL int64 preDecrementBigInt(const char* desc = "<lvalue>");
    DLLLOCAL int64 postIncrementBigInt(const char* desc = "<lvalue>");
    DLLLOCAL int64 postDecrementBigInt(const char* desc = "<lvalue>");

    DLLLOCAL double plusEqualsFloat(double v, const char* desc = "<lvalue>");
    DLLLOCAL double minusEqualsFloat(double v, const char* desc = "<lvalue>");
    DLLLOCAL double multiplyEqualsFloat(double v, const char* desc = "<lvalue>");
    DLLLOCAL double divideEqualsFloat(double v, const char* desc = "<lvalue>");
    DLLLOCAL double preIncrementFloat(const char* desc = "<lvalue>");
    DLLLOCAL double preDecrementFloat(const char* desc = "<lvalue>");
    DLLLOCAL double postIncrementFloat(const char* desc = "<lvalue>");
    DLLLOCAL double postDecrementFloat(const char* desc = "<lvalue>");

    DLLLOCAL void plusEqualsNumber(QoreValue r, const char* desc = "<lvalue>");
    DLLLOCAL void minusEqualsNumber(QoreValue r, const char* desc = "<lvalue>");
    DLLLOCAL void multiplyEqualsNumber(QoreValue r, const char* desc = "<lvalue>");
    DLLLOCAL void divideEqualsNumber(QoreValue r, const char* desc = "<lvalue>");
    DLLLOCAL void preIncrementNumber(const char* desc = "<lvalue>");
    DLLLOCAL void preDecrementNumber(const char* desc = "<lvalue>");
    //! increments a number lvalue; returns the old value if \a ref_rv is true, or nullptr if an exception was raised
    DLLLOCAL QoreNumberNode* postIncrementNumber(bool ref_rv, const char* desc = "<lvalue>");
    //! decrements a number lvalue; returns the old value if \a ref_rv is true, or nullptr if an exception was raised
    DLLLOCAL QoreNumberNode* postDecrementNumber(bool ref_rv, const char* desc = "<lvalue>");

    DLLLOCAL QoreNumberNode* ensureUniqueNumber(const char* desc = "<lvalue>") {
        if (makeNumber(desc))
            return nullptr;

        if (val) {
            // For QoreLValue, we can use direct access to v.n
            AbstractQoreNode** p = &val->v.n;
            assert(get_node_type(*p) == NT_NUMBER);
            if (!(*p)->is_unique()) {
                // room for the save first (qore#8081)
                reserveTemp();
                AbstractQoreNode* old = (*p);
                (*p) = (*p)->realCopy();
                saveTemp(old);
            }
            return reinterpret_cast<QoreNumberNode*>(*p);
        }
        else {
            // For QoreValue, we need to use accessor methods
            assert(qv);
            AbstractQoreNode* node = qv->getInternalNode();
            assert(get_node_type(node) == NT_NUMBER);
            if (!node->is_unique()) {
                // room for the save first (qore#8081)
                reserveTemp();
                AbstractQoreNode* old = node;
                node = node->realCopy();
                saveTemp(old);
                // Update qv to point to the new node
                qv->set(node);
            }
            return reinterpret_cast<QoreNumberNode*>(node);
        }
    }

    DLLLOCAL int assign(QoreValue val, const char* desc = "<lvalue>", bool check_types = true,
            AssignmentMode mode = AssignmentMode::Normal);

    DLLLOCAL int assign(QoreValue val, const char* desc, LexicalSemanticPolicy policy,
            bool check_types = true, AssignmentMode mode = AssignmentMode::Normal);

    DLLLOCAL int assignNative(QoreValue val, const char* desc);

    //! assigns a value; \a WeakOrOpaque for the weak and opaque modes, whose handling is then compiled in: a weak
    //! assignment designates the container assigned (qore#7237), and both refuse a value that the lvalue's type
    //! converts to a copy (qore#7572); a parameter of the template, so that a normal assignment has no code for it
    template <bool Lexical, bool Native = false, bool WeakOrOpaque = false>
    DLLLOCAL int assignImpl(QoreValue val, const char* desc, bool check_types, AssignmentMode mode,
            LexicalSemanticPolicy policy);

    //! checks the value of an assignment whose target's type can bind a reference, or can convert an iterator to a
    //! list, or whose cached byte is not known yet (QoreTypeInfo::getStoreCheck()), out of line (qore#7391, qore#9672)
    /** A type that does neither is checked as assignImpl() checks it.  With an lvalue lock held, a value whose check
        would read an iterator is left to the retry of the store (deferConversion()), and otherwise the check runs
        with a QoreReferenceBindProbe; if it records a reference, nothing is stored: the value and the references go to
        the retry of the store, and -1 is returned with no exception, or with REFERENCE-BIND-ERROR if the helper has no
        retry.  With no lvalue lock held, the references are bound inline.

        @param weak_source the container that a weak or opaque assignment assigns (see assignImpl()), or no value:
        a conversion of it to a copy is refused before the store is deferred, as the retry assigns the converted value
        (qore#7572)
        @param mode the mode of the assignment: the conversion of a weak or opaque assignment refuses to wrap the value
        in a new list (QoreTypeInfo::acceptAssignmentWeak(); qore#7619)

        @return -1 if the value was not stored (an exception was raised, or the store is made again), 0 if the
        assignment continues
    */
    template <bool Lexical, bool Native>
    DLLLOCAL int checkTypesMayBind(QoreValue& n, const char* desc, LexicalSemanticPolicy policy,
            const QoreValue& weak_source, AssignmentMode mode);

    //! drops the member notifications of a store that is made again; the next round adds them again (qore#7391)
    DLLLOCAL void dropMemberNotifications();

    //! leaves the store of \a n unmade until the references \a pairs, which its check recorded, are bound (qore#7391)
    /** With a retry, nothing is stored: the entries created to reach the target are removed, its member notifications
        are dropped, and the retry takes \a n, \a pairs and the exception that the check raised after it recorded
        them, if any; without a retry, the store fails closed with REFERENCE-BIND-ERROR.

        @param n the value
        @param pairs the references to bind
        @param ti the type of the target that the next round takes again if the store makes a container of a union for
        it, or nullptr for an operation on a container (see QoreBindRetry::getTargetType(); qore#9672)

        @return -1
    */
    DLLLOCAL int deferBinds(QoreValue& n, QoreReferenceBindPairList& pairs, const QoreTypeInfo* ti);

    //! allocates the retry of a store site that has one, if it has none yet; returns false if the site has no retry
    DLLLOCAL bool allocBindRetry();

    //! leaves the store unmade as deferBinds() does: removes the entries created to reach the target (qore#7391)
    DLLLOCAL void leaveStoreUnmade();

    DLLLOCAL QoreValue removeValue(bool for_del);

    //! replaces a weak reference to a list or a hash given to a weak assignment with its container (qore#7405)
    DLLLOCAL __attribute__((cold)) void lockWeakAssignmentSource(QoreValue& n);
    DLLLOCAL QoreValue remove(bool& static_assignment);

    DLLLOCAL void setDelta(int dt) {
        assert(!rdt);
        rdt = dt;
    }

    //! Returns the type of the container that a delete or remove of an element, a key, a slice or a range changes
    /** a list or a hash that the lvalue holds through a weak reference is changed itself, as an element or a key
        assigned through the weak reference is (qore#7306): NT_WEAKREF_LIST gives NT_LIST and NT_WEAKREF_HASH gives
        NT_HASH; getRemovalList() and getRemovalHash() give the container

        @param t the type of the lvalue (getType()), which the removers read once
    */
    DLLLOCAL static qore_type_t getRemovalType(qore_type_t t) {
        // one test for both: the type values are adjacent
        static_assert(NT_WEAKREF_LIST == NT_WEAKREF_HASH + 1, "NT_WEAKREF_HASH and NT_WEAKREF_LIST are adjacent");
        if (static_cast<unsigned>(t - NT_WEAKREF_HASH) <= 1) [[unlikely]] {
            return t == NT_WEAKREF_LIST ? NT_LIST : NT_HASH;
        }
        return t;
    }

    //! Returns the list that a delete or remove changes when getRemovalType() is NT_LIST
    /** @param t the type of the lvalue (getType())

        @return the lvalue's own list, made unique, or the list of the weak reference that the lvalue holds, which the
        helper holds until it is destroyed and which is changed in place (qore#7306); nullptr if the list of the weak
        reference was freed, in which case LIST-ERROR was raised

        A list freed under a weak reference and a copy of one (qore#7163) are empty: the removers check the lvalue's
        own list only when they remove nothing from it (qore_list_private::checkRemovalValid()), which costs nothing
        when they remove an element; inlined explicitly, as the code it replaced on the paths of the removers is (the
        callgrind rows rl, rh and dh)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreListNode* getRemovalList(qore_type_t t) {
        assert(t == getType());
        if (t == NT_WEAKREF_LIST) [[unlikely]] {
            return getWeakRemovalList();
        }
        assert(t == NT_LIST);
        ensureUnique();
        dbgLockedRemovalPoint("list");
        return getValue().get<QoreListNode>();
    }

    //! Returns the hash that a delete or remove changes when getRemovalType() is NT_HASH; see getRemovalList()
    /** @param t the type of the lvalue (getType())

        @return the lvalue's own hash, made unique, or the hash of the weak reference that the lvalue holds; nullptr
        if the hash of the weak reference was freed, in which case HASH-ERROR was raised
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreHashNode* getRemovalHash(qore_type_t t) {
        assert(t == getType());
        if (t == NT_WEAKREF_HASH) [[unlikely]] {
            return getWeakRemovalHash();
        }
        assert(t == NT_HASH);
        ensureUnique();
        dbgLockedRemovalPoint("hash");
        return getValue().get<QoreHashNode>();
    }

    //! In a debug build, a test can hold the thread here, between the read of the reference count of the container and
    //! its change, if the helper holds the lock of lockWeakWrite(); see dbg_hold_locked_change()
    DLLLOCAL void dbgLockedRemovalPoint([[maybe_unused]] const char* point) {
#ifdef DEBUG
        if (cold_flags & ColdWeakWriteLocked) [[unlikely]] {
            qore_dbg_locked_change_point(point);
        }
#endif
    }

    //! setDelta() for a container that a delete or remove changed (getRemovalList(), getRemovalHash())
    /** the container of a weak reference (\a weak) is not counted by the lvalue that holds the weak reference, so its
        change is not one of the lvalue's (qore#7306); the counts of the container's own holders are not known here
        (#7318)
    */
    DLLLOCAL void setRemovalDelta(int dt, bool weak) {
        if (!weak) {
            setDelta(dt);
        }
    }

private:
    //! getRemovalList() for a weak reference to a list
    DLLLOCAL __attribute__((cold)) QoreListNode* getWeakRemovalList();

    //! getRemovalHash() for a weak reference to a hash
    DLLLOCAL __attribute__((cold)) QoreHashNode* getWeakRemovalHash();
};

#if !defined(DEBUG) && defined(__LP64__) && defined(__linux__)
// QoreIRInterpreter::execute() holds two helpers in its frame: with a larger helper its frame passes a page, and
// -fstack-clash-protection then probes the stack in the prologue of each call of execute() (qore#7882); a new member
// goes in the padding of the flags (see rdt) or makes up for its size elsewhere
static_assert(sizeof(LValueHelper) <= 392, "LValueHelper must not grow: it is in the frame of every interpreter call");
#endif

//! The keys and indices of the lvalue path of an AST store, evaluated by its store site before its helper (qore#7391)
/** A store whose check records reference elements to bind under its lvalue lock is made again after they have been
    bound with no lock held, and its path is resolved again for it.  The key expressions of the path are evaluated once
    per store: a store site whose path has a key expression that can give another value or have a side effect when it
    is evaluated again (see qore_lvalue_store_keys_first()) evaluates the keys first into this object, which it owns,
    and resolves the path of the first round and of each retry with them (LValueHelper::resolveWithKeys()).  The keys
    are evaluated as LValueHelper::evalPathKeys() evaluates the keys of a path (qore#5753): from the root out, each a
    statement of its own, a value borrowed from a variable with a reference of its own; the other stores resolve their
    path as any helper does.

    The keys are released when the object is destroyed, after the helpers of the store site.
*/
class QoreStorePathKeys {
public:
    DLLLOCAL explicit QoreStorePathKeys(ExceptionSink* xsink) : xsink(xsink) {
    }

    DLLLOCAL ~QoreStorePathKeys();

    QoreStorePathKeys(const QoreStorePathKeys&) = delete;
    QoreStorePathKeys& operator=(const QoreStorePathKeys&) = delete;

    //! evaluates the keys and indices of the lvalue path \a exp, from the root out
    /** @return -1 if a key raised an exception, 0 if not
    */
    DLLLOCAL int eval(const QoreValue& exp);

    //! returns the number of keys, which LValueHelper::resolveWithKeys() gives the steps of the path
    DLLLOCAL size_t size() const {
        return store.count;
    }

    //! returns the key at position \a i, the one nearest the root first, borrowed from this object
    DLLLOCAL const QoreValue& get(size_t i) const {
        assert(i < store.count);
        return const_cast<LValueHelper::PathKeyStore&>(store).data()[i].value;
    }

private:
    //! the keys, each with a reference of this object if needs_deref is set
    LValueHelper::PathKeyStore store;
    ExceptionSink* xsink;

    //! evaluates the keys of the path \a n, those nearer the root first
    DLLLOCAL int evalIntern(const QoreValue& n);
};

//! returns true if a store site evaluates the keys of the AST lvalue path \a exp first (QoreStorePathKeys, qore#7391)
/** A store made again resolves its path again: a path whose keys and indices are all constants, or reads of local
    variables that nothing but the code of their own frame can change (see the definition), is resolved again with them
    evaluated again, which gives the same keys with no side effect; any other key expression is evaluated first.
    Decided when the code runs, as a local variable becomes closure-bound when a reference to it is taken or a closure
    captures it, which can be parsed after the store.
*/
DLLLOCAL bool qore_lvalue_store_keys_first(const QoreValue& exp);

//! How an AST store site resolves its lvalue path, decided when it first runs (qore#7391)
/** One byte of the node of the store site, tested once on its normal path: Known alone for a path resolved as any
    helper resolves it (also by a retry, see qore_lvalue_store_keys_first()), with KeysFirst for a path whose keys the
    store site evaluates first; a store site can add flags of its own, decided with the mode, so that its normal path
    tests them with the same instruction
*/
class QoreStorePathMode {
public:
    //! the mode has been decided
    static constexpr uint8_t Known = 1;
    //! the store site evaluates the keys of its path first (QoreStorePathKeys)
    static constexpr uint8_t KeysFirst = 2;
    //! the first flag of a store site
    static constexpr uint8_t SiteFlag = 4;

    DLLLOCAL QoreStorePathMode() = default;

    //! a copy of a node decides its mode again
    DLLLOCAL QoreStorePathMode(const QoreStorePathMode&) {
    }

    DLLLOCAL QoreStorePathMode& operator=(const QoreStorePathMode&) {
        mode.store(0, std::memory_order_relaxed);
        return *this;
    }

    //! returns the mode, or 0 if it has not been decided yet
    DLLLOCAL uint8_t get() const {
        return mode.load(std::memory_order_relaxed);
    }

    //! decides the mode of the store of the lvalue path \a exp, with the flags \a site_flags of the store site
    /** Out of line: called by the first run of the store site; another thread that runs it first decides the same mode

        @return the mode
    */
    DLLLOCAL uint8_t set(const QoreValue& exp, uint8_t site_flags = 0) const;

    //! records the mode of a store site that decides whether it evaluates the keys of its paths first itself
    DLLLOCAL uint8_t setKeysFirst(bool keys_first, uint8_t site_flags = 0) const {
        uint8_t m = Known | (keys_first ? KeysFirst : 0) | site_flags;
        mode.store(m, std::memory_order_relaxed);
        return m;
    }

private:
    mutable std::atomic<uint8_t> mode{0};
};

//! no lvalue: the expression given to a helper constructor by a store site that resolves its path with the keys that it
//! evaluated first (LValueHelper::resolveWithKeys(), qore#7391), so that it shares the code of its normal path
DLLLOCAL extern const QoreValue qore_store_no_lvalue;

//! resolves the AST lvalue \a exp in \a lvh, an empty helper, for the first round of a store site that decides its mode
//! or for a round of a store made again (qore#7391)
/** With the keys that the store site evaluated first if \a keys is not nullptr, otherwise as any helper resolves it;
    NOTHING, which has no lvalue, is not resolved, as by the helper constructors (issue #6480)

    @return -1 if the lvalue could not be resolved (an exception was raised, or there is no lvalue), 0 if it was
*/
DLLLOCAL int qore_store_resolve_lvalue(LValueHelper& lvh, const QoreValue& exp, const QoreStorePathKeys* keys);

//! as above, with a runtime configuration
DLLLOCAL int qore_store_resolve_lvalue(LValueHelper& lvh, const QoreValue& exp, RuntimeConfig& rc,
        const QoreStorePathKeys* keys);

//! Makes the retries of a store whose first round recorded reference elements to bind (qore#7391)
/** Out of line and cold: called only when the first round of the store left \a retry pending.  Each round binds the
    references recorded with no lvalue lock held (QoreBindRetry::again()), resolves the target again with \a resolve,
    and assigns the value that the last round converted with \a assign; see qore_store_with_bind_retry()

    @return 0 if the store was made, -1 if not (an exception was raised)
*/
template <typename Resolve, typename Assign>
QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_store_bind_retry_rounds(QoreBindRetry& retry, ExceptionSink* xsink,
        bool for_assignment, Resolve&& resolve, Assign&& assign) {
    while (retry.again()) {
        LValueHelper lvh(xsink, for_assignment);
        lvh.setBindRetry(retry);
        // the value that the retry holds is released with it if the target cannot be resolved
        if (resolve(lvh)) {
            return -1;
        }
        assert(retry.hasValue());
        if (!assign(lvh, retry.takeValue())) {
            return 0;
        }
    }
    return -1;
}

//! Makes the retries of a store whose first round left its helper \a lvh pending, in \a lvh itself (qore#7391)
/** Out of line and cold: called only when the first round of the store left \a lvh pending
    (LValueHelper::isBindPending()).  The helper is released with its locks (LValueHelper::releaseForBindRetry()), and
    each round binds the references recorded with no lvalue lock held (QoreBindRetry::again()), resolves the target
    again in \a lvh with \a resolve, and assigns the value that the last round converted with \a assign.  When the store
    is made, \a lvh holds its target as after a store made in one round, so that the store site goes on with it as it
    does on its normal path.

    @param lvh the helper of the store site
    @param resolve <tt>int (LValueHelper&)</tt>: resolves the target of the store; returns non-zero, with an exception,
    if it cannot be
    @param assign <tt>int (LValueHelper&, QoreValue)</tt>: assigns the value given, which it owns, and returns the
    result of LValueHelper::assign()

    @return 0 if the store was made, -1 if not (an exception was raised)
*/
template <typename Resolve, typename Assign>
QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_store_bind_retry_continue(LValueHelper& lvh, Resolve& resolve,
        Assign& assign) {
    QoreBindRetry retry;
    lvh.releaseForBindRetry(retry);
    while (retry.again()) {
        // the helper holds the retry, with the references bound already and the value of the last round, which it
        // releases after its locks if the round does not take them
        lvh.adoptBindRetry(retry);
        if (resolve(lvh)) {
            return -1;
        }
        if (!assign(lvh, lvh.takeBindRetryValue())) {
            return 0;
        }
        if (!lvh.isBindPending()) {
            return -1;
        }
        lvh.releaseForBindRetry(retry);
    }
    return -1;
}

//! Makes the retries of an AST store whose first round left its helper \a lvh pending (qore#7391)
/** Out of line and cold: the lvalue \a exp is resolved again in \a lvh for each round (qore_store_resolve_lvalue()),
    with \a keys if the store site evaluated the keys of its path first, and \a op makes the operation of the store
    again; see qore_ast_store()

    @return 0 if the store was made, -1 if not
*/
template <typename Op>
QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_ast_store_bind_retry(LValueHelper& lvh, const QoreValue& exp,
        const QoreStorePathKeys* keys, Op& op) {
    auto resolve = [&exp, keys](LValueHelper& h) -> int {
        return qore_store_resolve_lvalue(h, exp, keys);
    };
    return qore_store_bind_retry_continue(lvh, resolve, op);
}

//! as above, with a runtime configuration
template <typename Op>
QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_ast_store_bind_retry(LValueHelper& lvh, const QoreValue& exp,
        RuntimeConfig& rc, const QoreStorePathKeys* keys, Op& op) {
    auto resolve = [&exp, &rc, keys](LValueHelper& h) -> int {
        return qore_store_resolve_lvalue(h, exp, rc, keys);
    };
    return qore_store_bind_retry_continue(lvh, resolve, op);
}

//! Makes an AST store whose operation \a op runs on the lvalue \a exp, binding its reference elements outside its locks
/** The first round runs the code of a store with no retry: the helper is made as by a store site with no retry (with
    the keys \a keys of the path if \a KeysFirst), and \a op makes the operation; if it fails because its check recorded
    reference elements to bind (LValueHelper::isBindPending(), tested only after a failure), the store is made again out
    of line (qore_ast_store_bind_retry()).  A store site that is not an assignment enables the retry of the helper in
    \a op, before the check that can record references (qore#7391).

    @param for_assignment the \a for_assignment argument of the helper
    @param keys the keys of the path, evaluated first, if \a KeysFirst, otherwise nullptr
    @param op <tt>int (LValueHelper&, QoreValue)</tt>: makes the operation of the store on the target that the helper
    holds; given the value that the last round converted, which it owns, for a retry (no value for the first round and
    for a container operation, which takes its operand again); returns 0 if the store was made, -1 if not

    @return 0 if the store was made, -1 if not
*/
template <bool KeysFirst, typename Op>
QORE_INTERN_ALWAYS_INLINE int qore_ast_store(const QoreValue& exp, ExceptionSink* xsink, bool for_assignment,
        const QoreStorePathKeys* keys, Op& op) {
    // get ptr to current value (lvalue is locked for the scope of the LValueHelper object)
    LValueHelper lvh(KeysFirst ? qore_store_no_lvalue : exp, xsink, false, for_assignment);
    if constexpr (KeysFirst) {
        if (lvh.resolveWithKeys(exp, *keys)) {
            return -1;
        }
    }
    if (!lvh) {
        return -1;
    }
    if (!op(lvh, QoreValue())) {
        return 0;
    }
    if (!lvh.isBindPending()) [[likely]] {
        return -1;
    }
    return qore_ast_store_bind_retry(lvh, exp, keys, op);
}

//! Makes an AST store whose store site's mode is not QoreStorePathMode::Known alone, out of line (qore#7391)
/** For the first run of the store site, which decides \a mode, and for a store site whose path has key expressions that
    are evaluated first, here, where the helper evaluates them; see qore_ast_store()
*/
template <typename Op>
QORE_INTERN_NOINLINE int qore_ast_store_slow(const QoreStorePathMode& mode, const QoreValue& exp,
        ExceptionSink* xsink, bool for_assignment, Op& op) {
    uint8_t m = mode.get();
    if (!m) {
        m = mode.set(exp);
    }
    if (!(m & QoreStorePathMode::KeysFirst)) {
        return qore_ast_store<false>(exp, xsink, for_assignment, nullptr, op);
    }
    // released after the helper
    QoreStorePathKeys keys(xsink);
    if (keys.eval(exp)) {
        return -1;
    }
    return qore_ast_store<true>(exp, xsink, for_assignment, &keys, op);
}

//! Makes a store whose target has no key expressions to evaluate, binding its reference elements outside its locks
/** If the check of the value records reference elements to bind under the lvalue lock of the target, nothing is
    stored, the helper is released with its locks, the references are bound, and the target is resolved and the store
    made again with the value that the first round converted (see QoreReferenceBind.h; qore#7391).  For a store whose
    target is resolved from values that the caller evaluated already (a variable, a member, the path of an IR or a
    JIT/AOT instruction with its evaluated keys), which are resolved again for each round with no expression evaluated
    again.  The first round is made inline, as a store with no retry is, with the cost of a byte stored to enable the
    retry and of a test after a failed assignment; the retries are made out of line (qore_store_bind_retry_continue()).

    @param xsink the exception sink of the store
    @param for_assignment the \a for_assignment argument of the helper
    @param make_value <tt>QoreValue ()</tt>: returns the value of the first round, which the store owns; called once
    the target has been resolved, and not called if it cannot be
    @param resolve <tt>int (LValueHelper&)</tt>: resolves the target of the store; returns non-zero, with an exception,
    if it cannot be
    @param assign <tt>int (LValueHelper&, QoreValue)</tt>: assigns the value given, which it owns, with
    LValueHelper::assign() or assignNative() and returns its result; when the store is made, it also takes what the
    caller needs from the helper, such as the value of the assignment

    @return 0 if the store was made, -1 if not (an exception was raised)
*/
template <typename MakeValue, typename Resolve, typename Assign>
QORE_INTERN_ALWAYS_INLINE int qore_store_with_bind_retry_lazy(ExceptionSink* xsink, bool for_assignment,
        MakeValue&& make_value, Resolve&& resolve, Assign&& assign) {
    LValueHelper lvh(xsink, for_assignment);
    lvh.enableBindRetry();
    if (resolve(lvh)) {
        return -1;
    }
    if (!assign(lvh, make_value())) {
        return 0;
    }
    if (!lvh.isBindPending()) [[likely]] {
        return -1;
    }
    return qore_store_bind_retry_continue(lvh, resolve, assign);
}

//! As qore_store_with_bind_retry_lazy(), for a value that the store owns in every case (qore#7391)
/** @param value the value, which this function owns in every case: it is released after the locks of the helper if
    the store is not made
*/
template <typename Resolve, typename Assign>
QORE_INTERN_ALWAYS_INLINE int qore_store_with_bind_retry(ExceptionSink* xsink, bool for_assignment, QoreValue value,
        Resolve&& resolve, Assign&& assign) {
    // released after the locks of the helper if the store is not made
    ValueHolder holder(value, xsink);
    return qore_store_with_bind_retry_lazy(xsink, for_assignment, [&holder]() -> QoreValue {
            return holder.release();
        }, resolve, assign);
}

//! Makes a store through the reference \a ref, binding its reference elements outside its locks (qore#7391)
/** As qore_store_with_bind_retry_lazy(), for a target named by a reference, which is resolved again for each retry,
    as for any use of the reference

    @param ref the reference
    @param xsink the exception sink of the store
    @param make_value <tt>QoreValue ()</tt>: see qore_store_with_bind_retry_lazy()
    @param assign <tt>int (LValueHelper&, QoreValue)</tt>: see qore_store_with_bind_retry_lazy()
    @param for_assignment the \a for_assignment argument of the helper

    @return 0 if the store was made, -1 if not (an exception was raised)
*/
template <typename MakeValue, typename Assign>
QORE_INTERN_ALWAYS_INLINE int qore_reference_store_with_bind_retry_lazy(const ReferenceNode& ref,
        ExceptionSink* xsink, MakeValue&& make_value, Assign&& assign, bool for_assignment = false) {
    LValueHelper lvh(ref, xsink, false, for_assignment);
    if (!lvh) {
        return -1;
    }
    lvh.enableBindRetry();
    if (!assign(lvh, make_value())) {
        return 0;
    }
    if (!lvh.isBindPending()) [[likely]] {
        return -1;
    }
    // the reference is resolved again for each retry, as for any use of it
    auto resolve = [&ref](LValueHelper& h) -> int {
        return h.set(ref) || !h ? -1 : 0;
    };
    return qore_store_bind_retry_continue(lvh, resolve, assign);
}

//! As qore_reference_store_with_bind_retry_lazy(), for a value that the store owns in every case (qore#7391)
template <typename Assign>
QORE_INTERN_ALWAYS_INLINE int qore_reference_store_with_bind_retry(const ReferenceNode& ref, ExceptionSink* xsink,
        QoreValue value, Assign&& assign, bool for_assignment = false) {
    // released after the locks of the helper if the store is not made
    ValueHolder holder(value, xsink);
    return qore_reference_store_with_bind_retry_lazy(ref, xsink, [&holder]() -> QoreValue {
            return holder.release();
        }, assign, for_assignment);
}

class LValueRemoveHelper {
private:
    // not implemented
    LValueRemoveHelper(const LValueRemoveHelper&) = delete;
    LValueRemoveHelper& operator=(const LValueRemoveHelper&) = delete;
    void* operator new(size_t) = delete;

    DLLLOCAL void doRemove(const QoreSquareBracketsOperatorNode* op);
    DLLLOCAL void doRemove(const QoreSquareBracketsOperatorNode* op, const QoreParseListNode* l);
    DLLLOCAL void doRemove(const QoreSquareBracketsRangeOperatorNode* op);

protected:
    ExceptionSink* xsink;
    QoreLValueGeneric rv;
    bool for_del,
        direct_list = false;

public:
    DLLLOCAL LValueRemoveHelper(const ReferenceNode& ref, ExceptionSink* n_xsink, bool fd);
    DLLLOCAL LValueRemoveHelper(const QoreValue& exp, ExceptionSink* n_xsink, bool fd);
    //! Removes the value of a local variable itself, as a variable reference to it does (VarRefNode::remove())
    DLLLOCAL LValueRemoveHelper(LocalVar& var, ExceptionSink* n_xsink, bool fd);

    //! Releases what a removal that an exception ended removed
    /** A list of selectors (l[a, b..c]) whose later selector raises an exception still removes what the earlier
        selectors selected (doRemove()); the removed values are then not taken by remove() or deleteLValue() and are
        released here, after the lvalue's lock (qore#5675)
    */
    DLLLOCAL ~LValueRemoveHelper() {
        releaseRemoved();
    }

    //! Releases what the removal removed and was not taken; also when memory that the removal needed could not be
    //! allocated (std::bad_alloc) in the constructor, whose exception skips the destructor (qore#7763)
    DLLLOCAL void releaseRemoved() {
        bool static_assignment = false;
        QoreValue v = rv.remove(static_assignment);
        if (!static_assignment) {
            v.discard(xsink);
        }
    }

    DLLLOCAL void doRemove(QoreValue exp);

    //! removes the lvalue that a reference refers to, in the context of the reference (qore#8094)
    /** The reference is resolved as for its other uses (RuntimeReferenceHelper): in its Program, with its object and
        class as the context of its lvalue expression (a reference to a member of \c self names the member of the
        object that created it), with the stack and circular references checked
    */
    DLLLOCAL void doRemoveReference(const ReferenceNode& ref);

    DLLLOCAL operator bool() const {
        return !*xsink;
    }

    DLLLOCAL ExceptionSink* getExceptionSink() const {
        return xsink;
    }

    DLLLOCAL bool forDel() const {
        return for_del;
    }

    DLLLOCAL void doRemove(QoreLValueGeneric& qv, const QoreTypeInfo* ti) {
        rv.assignSetTakeInitial(qv);
    }

    DLLLOCAL QoreValue removeValue();
    DLLLOCAL QoreValue remove(bool& static_assignment);

    DLLLOCAL void deleteLValue();
};

struct lvinfo {
    QoreLValueGeneric* val;
    const QoreTypeInfo* typeInfo;

    DLLLOCAL lvinfo(QoreLValueGeneric* val, const QoreTypeInfo* typeInfo) : val(val), typeInfo(typeInfo) {
    }
};


//! replaces a value with its opaque representation, for an opaque assignment (@=)
/** Applied by the execution tiers that build the stored representation themselves instead of
    delegating to LValueHelper::assign().  Objects, hashes and lists are converted; every other
    value, including a value that is already a weak reference, is left unchanged.  A converted
    value holds its own reference, so the caller must release the reference it held before the
    call once the store has taken its own.

    A weak representation is made with qore_rt_make_designated_weak_value() or LValueHelper::assign(), which decide
    first whether the container itself or a copy is designated (qore#9670).

    @param val the value to convert in place

    @return true if the value was converted, so that the caller must release the converted value once the store has
    taken its own reference
*/
DLLLOCAL bool qore_make_opaque_value(QoreValue& val);

//! Checks that the lvalue's type kept the list or hash \a source of a weak or opaque assignment as it is
/** Every conversion to a copy, also one that only strips the container's type, is an error, as the weak or opaque
    reference would designate the copy, a temporary, instead of the value assigned (qore#7572, which replaces the
    container kept in place of a stripped copy of qore#7237)

    @param source the container assigned, or a weak reference to it
    @param converted the value that the lvalue's type converted it to
    @param weak true for a weak assignment (:=), false for an opaque assignment (@=)
    @param target_ti the type of the lvalue
    @param xsink the exception sink, which must not be null

    @return 0 if the type kept the value, 1 if it copied a container without a type of its own only to tag it as a
    container of auto (a hash<auto!> or list<auto!> lvalue given a shared one: the container assigned is kept in place
    of the copy), or -1 if it converted it to a copy (an exception is raised)
*/
DLLLOCAL int qore_weak_assignment_conversion(const QoreValue& source, const QoreValue& converted, bool weak,
        const QoreTypeInfo* target_ti, ExceptionSink* xsink);

//! returns true if the value is a weak or opaque reference to an object, hash or list
/** These are the representations that hold their target indirectly, so that a store which built
    one must release the reference taken when it was built.
*/
DLLLOCAL bool qore_is_indirect_ref_value(const QoreValue& val);

//! Returns the description of the error of a weak (:=) or opaque (@=) assignment of a container that the lvalue's type
//! would convert to a copy (qore#7572)
/** The type of the lvalue (an untyped list element or hash key, any, hash, *hash, list, softlist, hash<auto!>, ...)
    strips the complex type of the value, which makes a copy of it; the weak or opaque reference would designate that
    copy, a temporary, instead of the value assigned, so the assignment is refused at parse time where the types are
    known, and at run time otherwise

    @param weak true for a weak assignment (:=), false for an opaque assignment (@=)
    @param value_type the type of the value assigned
    @param target_type the type of the lvalue
*/
DLLLOCAL QoreStringNode* qore_weak_store_conversion_desc(bool weak, const char* value_type, const char* target_type);

//! What a softlist lvalue would make of the value of a weak or opaque assignment (qore#7619)
enum class QoreWeakWrapKind {
    Value,      //!< a value that is not a list, which it wraps in a new list
    NoValue,    //!< no value (NOTHING or NULL), which it converts to a new empty list
    Either,     //!< a value whose type allows both (ex: \c *int at parse time)
};

//! Returns the description of the error of a weak (:=) or opaque (@=) assignment of a value that the lvalue's type
//! would wrap in a new list (qore#7619)
/** A softlist lvalue (softlist, *softlist, softlist<T>) wraps a value that is not a list in a new list, and a softlist
    lvalue that does not take NOTHING converts no value (NOTHING or NULL) to a new empty list; the weak or opaque
    reference would designate that list, a temporary, instead of the value assigned, so the assignment is refused at
    parse time where the types are known, and at run time by the conversion (QoreTypeInfo::acceptAssignmentWeak())

    @param weak true for a weak assignment (:=), false for an opaque assignment (@=)
    @param value_type the type of the value assigned
    @param target_type the type of the lvalue
    @param kind what the lvalue makes of the value: it wraps it in a new list, converts no value (NOTHING or NULL) to
    a new empty list, or either (a value whose type allows both)
*/
DLLLOCAL QoreStringNode* qore_weak_store_wrap_desc(bool weak, const char* value_type, const char* target_type,
        QoreWeakWrapKind kind);

//! Returns the description of the error of a weak (:=) or opaque (@=) assignment of an iterator that the lvalue's
//! list type would materialize to a new list (qore#7619)
/** The reference would designate the new list, a temporary, instead of the value assigned

    @param weak true for a weak assignment (:=), false for an opaque assignment (@=)
    @param value_type the type of the iterator
    @param target_type the type of the lvalue
*/
DLLLOCAL QoreStringNode* qore_weak_store_iterator_desc(bool weak, const char* value_type, const char* target_type);

//! Returns true if a list that the conversion of a value of the given type gives is a new list that wraps it, or that
//! it made of no value (qore#7619)
/** A list, or a weak reference to one, is the list assigned (or its copy, which qore_weak_assignment_conversion()
    checks), and a reference assigns the value of the lvalue that it designates
*/
DLLLOCAL bool qore_weak_value_may_wrap(qore_type_t value_type);
//! Returns true if an lvalue of the given declared type that has no value is vivified as an untyped list
/** As the AST interpreter vivifies it (LValueHelper::doListLValue(), LValueHelper::navigatePath()): an untyped
    declaration (none, any, list, *list, softlist, *softlist) takes an untyped list (issue #3429, qore#7573), which the
    IR interpreter and native code vivify as well, so that the value of the assignment is the element as stored
    (qore#7589)
*/
DLLLOCAL bool qore_lvalue_vivifies_untyped_list(const QoreTypeInfo* ti);

//! Assigns a value through the reference that an element of a container holds, as the AST interpreter assigns an
//! element that holds a reference (LValueHelper::doLValue() follows it; qore#6661)
/** @param cur the element's current value
    @param val the value assigned, which is referenced for the assignment
    @param xsink for an exception of the assignment (a type error of the referenced lvalue)

    @return true if \a cur is a reference, through which \a val was assigned (or an exception raised), false if it is
    not one, and the element takes the value as usual
*/
DLLLOCAL bool qore_assign_through_element_reference(const QoreValue& cur, const QoreValue& val,
        ExceptionSink* xsink);

//! As qore_assign_through_element_reference(), and \a res takes a reference to the value stored after a successful
//! assignment: the value of the assignment, as the AST interpreter gives it (LValueHelper::getReferencedValue();
//! qore#7589)
DLLLOCAL bool qore_assign_through_element_reference(const QoreValue& cur, const QoreValue& val,
        ExceptionSink* xsink, QoreValue& res);

//! Removes the element with the given index from the value of an lvalue, as the remove operator does
/** As LValueRemoveHelper::doRemove() does for an index operator with a single index: a list loses the element and
    returns it, a string or a binary object returns the character or the byte at the index and is not changed, and
    any other value - a hash, a weak reference to a list, an integer - is removed from the lvalue itself and
    returned.  A negative index counts from the end with %negative-offsets and raises NEGATIVE-LIST-INDEX otherwise.

    @param lvh the lvalue holding the container, after LValueHelper::startContainerRemoval()
    @param index the index
    @param xsink for exceptions
    @param for_del true for delete, false for remove (for the error of an element that cannot be left without a value,
    see qore_list_private::prepareElementRemoval(), and the operator named by INVALID-ENCODING, qore#6595)

    @return the value removed, owned by the caller
*/
DLLLOCAL QoreValue qore_lvalue_remove_index(LValueHelper& lvh, int64 index, ExceptionSink* xsink, bool for_del);

#endif // _QORE_VARIABLE_H
