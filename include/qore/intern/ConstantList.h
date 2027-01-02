/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ConstantList.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    constants can only be defined when parsing
    constants values will be substituted during the 2nd parse phase

    reads and writes are (must be) wrapped under the program-level parse lock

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

#ifndef _QORE_CONSTANTLIST_H

#define _QORE_CONSTANTLIST_H

#include <qore/common.h>
#include "qore/intern/ParseNode.h"
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreDebugLiveCount.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class qore_ns_private;
class qore_class_private;

//! parse-time thread-local depth of constant value initialization currently in progress
/** Incremented for the duration of each ConstantEntry::parseInit() (via ConstantEntryInitHelper).  While this
    is non-zero the parser is folding a constant value, and callee function/method BODIES must not be eagerly
    parse-initialized at call sites (only their signatures) - see FunctionCallBase::parseArgsVariant().  A
    constant's value only ever needs the callee's signature (return type) at parse time; its value is computed
    later at parseCommitRuntimeInit.  Eagerly parse-initializing a callee body during constant folding forces
    value-initialization of every constant that body references, which manufactures spurious, commit-order
    (file-glob) dependent "recursive constant reference" cycles. */
extern thread_local constinit unsigned qore_constant_init_depth;

//! returns true if the parser is currently folding a constant value (qore_constant_init_depth != 0)
static inline bool qore_parse_in_constant_init() {
    return qore_constant_init_depth != 0;
}

//! Lets the declarations of the build group that are already loaded satisfy source-symbol manifest matches
/** Used where a value declared in source is evaluated at parse time, which must evaluate the real provider if it is
    available: the initializer of a constant and the value of an enum member (see
    qore_aot_set_allow_preloaded_source_symbols())
*/
class AOTPreloadedSourceSymbolResolutionHelper {
public:
    DLLLOCAL AOTPreloadedSourceSymbolResolutionHelper()
            : old(qore_aot_set_allow_preloaded_source_symbols(true)) {
    }

    DLLLOCAL ~AOTPreloadedSourceSymbolResolutionHelper() {
        qore_aot_set_allow_preloaded_source_symbols(old);
    }

    AOTPreloadedSourceSymbolResolutionHelper(const AOTPreloadedSourceSymbolResolutionHelper&) = delete;
    AOTPreloadedSourceSymbolResolutionHelper& operator=(const AOTPreloadedSourceSymbolResolutionHelper&) = delete;

private:
    bool old;
};

class QoreException;

//! Returns the last exception of the parse exception sink of the current Program, or nullptr
DLLLOCAL const QoreException* qore_parse_exception_tail();

//! Describes the exceptions in \a xsink after \a prev_tail as raised while initializing the declaration \a name
/** Each description gets " (while initializing <what> '<name>')", and an exception without a location is located at
    \a loc
*/
DLLLOCAL void qore_describe_init_exceptions(ExceptionSink& xsink, const QoreException* prev_tail, const char* what,
        const char* name, const QoreProgramLocation* loc);

// tricky structure that holds 2 types of pointers and a flag in the space of 1 pointer
// the flag is in the low bit since memory has to be aligned anyway we have at a few bits of space for flags
struct ClassNs {
    // if the low bit is set, then ptr is a qore_ns_priv*, otherwise it's a qore_class_private
    size_t ptr;

    DLLLOCAL ClassNs(qore_class_private* qc) : ptr((size_t)qc) {
    }

    DLLLOCAL ClassNs(qore_ns_private* ns) {
        ptr = ((size_t)ns) | (size_t)1;
    }

    DLLLOCAL ClassNs(const ClassNs& old) : ptr(old.ptr) {
    }

    DLLLOCAL qore_class_private* getClass() const {
        return (!(ptr & (size_t)1)) ? (qore_class_private*)ptr : nullptr;
    }

    DLLLOCAL qore_ns_private* getNs() const {
        return (ptr & (size_t)1) ? (qore_ns_private*)(ptr & ~(size_t)1) : nullptr;
    }

    DLLLOCAL bool isNs() const {
        return (bool)(ptr & (size_t)1);
    }

#ifdef DEBUG
    DLLLOCAL const char* getType() const {
        return isNs() ? "namespace" : "class";
    }

    DLLLOCAL const char* getName() const;
#endif
};

class RuntimeConstantRefNode;
class ConstantEntry;
class ConstantList;

DLLLOCAL bool qore_is_deferred_runtime_init_exception(ExceptionSink* xsink);

//! An AOT constant initializer that module load could not execute; owned by the AOT runtime
struct AOTPendingConstantInit;

//! Runs the deferred AOT initializer of an unpopulated constant, if there is one
/** Module load runs AOT constant initializers in serialization order with a fix-point retry.  When that order
    cannot be satisfied — typically because an initializer depends on state another module is still building —
    the constant stays an unpopulated shell.  Running the initializer from the first read makes load order
    irrelevant: any dependency read from inside it is initialized on demand as well.

    @param ce the constant entry being read
    @param xsink Qore-language exception sink; the initializer's own exception is raised here

    @return 1 if the constant now has a value, 0 if there is nothing to run (the caller reports the constant as
        unavailable), -1 if the initializer failed and \a xsink holds the reason
*/
DLLLOCAL int qore_aot_run_pending_constant_init(ConstantEntry* ce, ExceptionSink* xsink);

//! Returns "err: desc" for the module-load failure recorded for an unpopulated AOT constant, or an empty string
DLLLOCAL std::string qore_aot_get_pending_constant_error(ConstantEntry* ce);

//! Returns true if this thread is already materializing the given constant's stored value
/** ConstantEntry::getReferencedValue() walks the value it returns, resolving the AOT constant references
    serialized inside it.  A reference that leads back to a constant already being walked further up the same
    call stack is a cycle in the serialized reference graph, and following it recurses until the stack
    overflows.  The state is per-thread because a cycle is always contained in one thread's call stack, which
    also keeps concurrent reads of the same constant race-free.

    @param ce the constant entry a reference is about to be resolved from
*/
DLLLOCAL bool qore_constant_deep_resolve_in_flight(const ConstantEntry* ce);

//! Returns the next value of the process-wide constant initialization counter
/** Stamped on a ConstantEntry when its value is finished; see ConstantEntry::getInitSeq().
*/
DLLLOCAL uint64_t qore_next_constant_init_seq();

//! The values and the entries of the constants that a Program, a namespace or a class releases (qore#8590)
/** Clearing constants at run time moves their values here, and the entries that it releases too; the values are
    released by releaseValues() or at destruction, the entries only at destruction.  Releasing a value can run a
    destructor that reads a constant through a reference compiled into the code (a RuntimeConstantRefNode, which
    holds its entry), also one released here: that read finds the entry, which has no value then (see
    ConstantEntry::released), and never a freed entry.
*/
class ConstantReleaseList {
public:
    //! @param xsink for the exceptions of the destructors run when the values are released
    /** @param active if not null, set to this list until the entries are deleted, so that a reference to a
        constant that is resolved by name during teardown finds the entry
        (qore_program_private::const_release_list; see findReleased())
    */
    DLLLOCAL ConstantReleaseList(ExceptionSink* xsink, ConstantReleaseList** active = nullptr);

    //! Releases the values, then deletes the entries
    DLLLOCAL ~ConstantReleaseList();

    //! Releases the values once, keeping the entries available for later destructors during Program teardown
    DLLLOCAL void releaseValues();

    //! The list that the values of the constants are appended to before releaseValues()
    DLLLOCAL QoreListNode& getValues() {
        return *values;
    }

    //! Takes an entry whose values were moved to getValues(), to delete it after the values are released
    DLLLOCAL void retire(ConstantEntry* ce);

    //! Keeps the entry that the cleared list \a cl had under its name, to be found until the entries are deleted
    /** Code compiled ahead of time resolves a reference to a constant by its name when the code first runs
        (qore_aot_resolve_constant_path_value()), where the other execution modes hold the entry from the parse; a
        reference that first runs during teardown finds the same entry here, which reads as no value
        if it was released (ConstantEntry::released), as in the other modes, and not an unknown constant
        (qore#8590)
    */
    DLLLOCAL void index(const ConstantList* cl, ConstantEntry* ce);

    //! Takes a reference to an entry that another list holds as well, released after the values (see index())
    /** The entry stays valid while it is indexed, also if the other holder releases it meanwhile

        @return false if the reference could not be kept (no memory), true if it was taken
    */
    DLLLOCAL bool holdShared(ConstantEntry* ce);

    //! Returns the entry that the cleared list \a cl had under \a name, or nullptr
    DLLLOCAL ConstantEntry* findReleased(const ConstantList* cl, const char* name) const;

private:
    ExceptionSink* xsink;
    QoreListNode* values;
    std::vector<ConstantEntry*> entries;
    //! the entries of the cleared lists, by list (see index())
    std::vector<std::pair<const ConstantList*, ConstantEntry*>> released;
    //! the entries that another list holds too, with a reference of their own (see holdShared())
    std::vector<ConstantEntry*> shared;
    //! the pointer that refers to this list while it is active, reset when the entries are deleted
    ConstantReleaseList** active;

    // not implemented
    ConstantReleaseList(const ConstantReleaseList&) = delete;
    ConstantReleaseList& operator=(const ConstantReleaseList&) = delete;
};

//! The error of the initializer of a constant, as text; see ConstantEntry::parseCommitRuntimeInit()
struct ConstantInitFailure;

class ConstantEntry : public QoreReferenceCounter {
    friend class ConstantEntryInitHelper;
    // deletes the entries whose values it released (qore#8590)
    friend class ConstantReleaseList;
    friend class RuntimeConstantRefNode;
    friend class ConstantList;

public:
    const QoreProgramLocation* loc;
    ParseWarnOptions pwo;
    LexicalSemanticPolicy semantic_policy;
    std::string name;
    //! the type; holds a reference to a mortal derived type: a constant entry is shared with other Programs
    //! (refSelf()) and can outlive the Program that made the type (issue #6419)
    QoreTypeRefSlot typeInfo;
    // Resolve the declared type after parsing all declarations to allow forward references.
    // Null for constants without a declared type and after resolution.
    QoreParseTypeInfo* parseTypeInfo = nullptr;
    //! For a class constant without a declared type, the initializer kind before any parse-time substitution
    std::string initializer_kind;
    QoreValue val{};
    //! The description of the first use of user code in the initialization expression, if any (qore#9207)
    /** Set when the constant is initialized at parse time (QoreParseContext::user_code), so that the value of a member
        of an enum, which cannot use user code, can refuse a reference to the constant while its value is still to be
        computed (RuntimeConstantRefNode::parseInitImpl())
    */
    std::string user_code;
    //! The flags that are set while a Program is parsed and do not change once it runs
    bool in_init : 1,     // being initialized
        pub : 1,          // public constant (modules only)
        builtin : 1,      // builtin vs user
        deferred_type : 1, // a declared type requiring resolution, even if the class signature already resolved it
        explicit_type : 1, // constant has an explicit declared type
        untyped_init : 1, // neither the constant nor its delayed initializer has a declared type (#10189)
        has_init_expr : 1, // had a delayed-eval init expression (for AOT)
        external_stub : 1, // qcc --stub declaration; value is supplied by the runtime host
        external_stub_dependent : 1, // initializer references an external stub constant
        runtime_dependent : 1, // builtin whose value depends on the running library; see setRuntimeDependent()
        mod_imported : 1 // copied into this Program by importing a module; never exported again
        ;

    //! The flags that change while the Program runs, when another thread can read the constant (importing a module,
    //! evaluating a constant): separate objects, as a bitfield shares a memory location with its neighbors
    std::atomic<bool> init;                      // already initialized
    std::atomic<bool> saved_val_set;             // saved_val contains a runtime value or preserved init expression
    std::atomic<bool> aot_shell_pending;         // AOT-deserialized shell whose init-func has not run
    //! true until the initializer that runs when the parse is committed has finished (see parseCommitRuntimeInit())
    std::atomic<bool> delayed_init;
    //! the number of threads that run the initializer; read and written with the value lock (runtimeValueLock())
    unsigned delayed_init_runners = 0;
    //! the class and the namespace that the constant is declared in, set with \ref delayed_init: the initializer runs
    //! in their context, whatever code reads the constant first; no class for a constant of a namespace
    const qore_class_private* init_class = nullptr;
    qore_ns_private* init_ns = nullptr;
    //! the ID of the Program that declares the constant, in which the initializer runs (ConstantInitProgramHelper), or
    //! QORE_NO_PROGRAM_ID; the copies of the entry keep it, as they keep the expression
    qore_program_id_t declaring_pgm_id;
    //! the error of the initializer, if it failed: \ref delayed_init stays set then, so each read goes through
    //! parseCommitRuntimeInit(), which raises it again; read and written with the value lock
    std::shared_ptr<const ConstantInitFailure> init_failure;
    //! true if \ref init_failure is set; the value is NOTHING then
    std::atomic<bool> init_failed{false};
    std::atomic<bool> aot_parse_shell_value_set; // a preloaded `.qo` shell supplied a compile-time value
    //! the values were moved to a ConstantReleaseList, which deletes the entry only after releasing them: a
    //! destructor run by their release that reads the constant gets no value, and no initializer runs (qore#8590)
    std::atomic<bool> released{false};

    //! true if the commit of a parse has run the initializer, or has reported its error: a later commit does not again
    /** Read and written only by a commit of the Program that declares the constant, with its parse lock
    */
    bool commit_init_done = false;

    //! deferred AOT initializer for an unpopulated shell, or nullptr; owned by the AOT runtime
    /** Copied with the entry so that every Program importing the same AOT module can run the initializer from
        its own copy; cleared once the value has been stored.
    */
    AOTPendingConstantInit* aot_pending_init = nullptr;

    //! where this constant's value falls in the order constant values were finished
    /** Copied with the entry, so importing a module preserves the relative order its constants were
        initialized in.  See getInitSeq() for what depends on it.
    */
    uint64_t init_seq = 0;

    DLLLOCAL ConstantEntry(const QoreProgramLocation* loc, const char* n, QoreValue v,
        const QoreTypeInfo* ti = nullptr, bool n_pub = false, bool n_init = false, bool n_builtin = false,
        ClassAccess n_access = Public, QoreParseTypeInfo* pti = nullptr);

    DLLLOCAL ConstantEntry(const ConstantEntry& old);

    DLLLOCAL void deref(ExceptionSink* xsink) {
        if (ROdereference()) {
            del(xsink);
            delete this;
        }
    }

    //! Releases a reference; the last one moves the values to \a l, which deletes the entry after releasing them
    DLLLOCAL void deref(ConstantReleaseList& l) {
        if (ROdereference()) {
            del(l.getValues());
            l.retire(this);
        }
    }

    DLLLOCAL void ref() const {
        ROreference();
    }

    DLLLOCAL ConstantEntry* refSelf() const {
        ref();
        return const_cast<ConstantEntry*>(this);
    }

    //! Where this constant's value falls in the order constant values were finished
    /** Initializing a constant resolves its initializer first, which initializes every constant that
        initializer reads.  Completion order is therefore a topological order of the "holds another constant's
        value" relation: whatever a constant folded in was finished before it was.

        The AOT writer records a shared value node under the lowest sequence that reaches it, which makes the
        constant that *defines* a shared value its owner and every constant aliasing or containing it a
        reference to it.  A reference then always names a constant finished earlier, which any unit able to
        see the holder has already loaded.

        Declaration order cannot be used for this: constant initializers are resolved lazily, so an entry may
        be created long before the constant its initializer reads.  One application declares
        `MapperFieldCodeTypeHelper::JavaTypeMap = OMQ::MapperProgram::JavaTypeMap` in a source parsed 115
        files ahead of the one declaring `MapperProgram::JavaTypeMap`, so by creation order the alias comes
        first.  Ranking the candidate paths cannot express it either: the traversal walks namespaces and
        classes in tree order, which has no relation to which source unit is upstream, and an alias whose
        class name sorts first then owned a value its own definer's object had to reference -- unresolvable
        for any consumer, since the alias is not one of the definer's predecessors.
    */
    DLLLOCAL uint64_t getInitSeq() const {
        return init_seq;
    }

    DLLLOCAL QoreValue getReferencedValue() const;

    //! getReferencedValue() for code that reads the constant: runs a delayed initializer, and returns its errors
    /** @param xsink receives the errors, also if the initializer is running (see parseCommitRuntimeInit())
    */
    DLLLOCAL QoreValue getReferencedValue(ExceptionSink* xsink) const {
        if (hasDelayedInit() && const_cast<ConstantEntry*>(this)->parseCommitRuntimeInit(xsink)) {
            return QoreValue();
        }
        return getReferencedValue();
    }

    //! Returns the stored value graph for AOT ownership discovery, with an owned reference
    /** References inside a preloaded constant belong to their targets. Resolving them here would let an
        older preloaded alias claim a newly parsed constant's nodes under the alias's earlier initialization
        sequence. It could also put temporary materialized containers in the reverse map.

        This accessor does not evaluate references or initializers; ordinary constant reads must continue
        to use getReferencedValue().

        @return an owned reference to the stored value graph
    */
    DLLLOCAL QoreValue getAOTOwnershipValue() const;

    DLLLOCAL const QoreValue getValue() const;

    //! Returns true if the constant's value has been initialized
    DLLLOCAL bool hasValue() const {
        return !aot_shell_pending && !external_stub
            && (saved_val_set || (init && val.getType() != NT_RTCONSTREF));
    }

    //! Supplies the value a preloaded `.qo` shell recorded for this pending constant
    /** A `qcc -c -L` parse can encounter a pending provider constant before its `__const_init` function can
        run. A whole-group parse can
        evaluate the provider's retained initializer during the consumer's parse, and evaluating a constant
        narrows its declared type to its value's type (see parseCommitRuntimeInit()), so the same source
        compiled the two ways published different declared types for every constant folded from a sibling --
        which invalidated every consumer on a mode change.  The provider records the value it computed itself
        (AOT format v15), and a parse reads it here.

        Only a qcc source parse reads this; at runtime the `__const_init` function remains the sole source of
        the value, so nothing about module load order changes.

        @param v the value the shell recorded; ownership is taken
    */
    DLLLOCAL void setAOTParseShellValue(QoreValue v) {
        if (aot_parse_shell_value_set) {
            aot_parse_shell_value.discard(nullptr);
        }
        aot_parse_shell_value = v;
        aot_parse_shell_value_set = true;
    }

    //! Returns true if a preloaded shell supplied a compile-time value for this constant
    /** A value is attached only where `.qo` declaration shells are preloaded for a compile
        (QoreAOTBinaryDeserializer::preload_parse_constant_values), so a runtime module load never has one and
        the `__const_init` function stays the only source of a constant's value there.
    */
    DLLLOCAL bool hasAOTParseShellValue() const {
        return aot_parse_shell_value_set;
    }

    //! Deep-resolves the AOT constant references inside a shell-supplied compile-time value
    /** The value is deserialized while sibling shells are still being registered, so references into other
        constants are left as deferred reference nodes; they have to be replaced with the values they name
        before any parse can fold the constant, or a reference node reaches a typed container and the parse
        fails with a RUNTIME-TYPE-ERROR naming an 'AOT constant path reference'.

        A reference that cannot be resolved drops the whole value rather than failing: without it the
        consuming parse defers the initializer exactly as it did before shells carried values at all.

        @param xsink exception sink used for the walk; any exception it takes is consumed here
    */
    DLLLOCAL void materializeAOTParseShellValue(ExceptionSink* xsink);

    DLLLOCAL const QoreTypeInfo* getParseTypeInfo() const {
        if (qore_aot_source_parse_active() && typeInfo == nothingTypeInfo
                && (aot_shell_pending || external_stub || external_stub_dependent || val.hasNode())) {
            return autoTypeInfo;
        }
        return QoreTypeInfo::hasType(typeInfo) ? typeInfo.get() : autoTypeInfo;
    }

    //! Stores the value a deferred AOT initializer computed (val + saved_val)
    /** The entry can be copied by another thread while the value is stored: every import of a module copies the
        entries of the module's Program, and module code loading another module stores that module's values
        there.  The store therefore holds the entry's value lock (see runtimeValueLock()), which the copy
        constructor takes as well, and a value it replaces is retired rather than freed (see retireValue()).

        @param result the value; ownership is taken
        @param xsink receives the error if the value does not have the declared type of the constant and cannot be
        converted to it; nothing is stored then
    */
    DLLLOCAL void setRuntimeValue(QoreValue result, ExceptionSink* xsink);

    //! Converts the value that an init function computed to the declared type of the constant, if it has one
    /** The references to other constants in the value are resolved first, which can run their initializers.  The
        conversion can run the initializers of the members of a hashdecl; converting the result again runs none, as it
        has all members, so the value is converted once and then stored in each entry of the constant.

        @param value the value; released and cleared in case of an error
        @param xsink receives the error

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int convertRuntimeValue(QoreValue& value, ExceptionSink* xsink) const;

    //! Resolves the constant references inside a value stored with setRuntimeValue()
    /** Resolving evaluates the constants referenced, which can run their deferred initializers, so no lock is
        held while it runs; the result replaces the stored value under the value lock, and only if the stored value
        is still the one that was resolved.
    */
    DLLLOCAL void materializeRuntimeRefs(ExceptionSink* xsink);

    //! Returns true if the initializer that runs when the parse is committed has not finished
    /** \a saved_val is the expression then, which is replaced and released when the initializer finishes: it is read
        only with the value lock, which a reference to it is taken with.  If this returns false, the calling thread
        sees the value, which is not freed before the entry (see retireValue()).  It stays true after an initializer
        that failed (see \ref init_failure).
    */
    DLLLOCAL bool hasDelayedInit() const {
        return delayed_init.load(std::memory_order_acquire);
    }

    //! Returns true if the calling thread runs the initializer
    DLLLOCAL bool inDelayedInit() const;

    //! Returns true if a Program declares the constant that is not the one with the given ID, if both are known
    DLLLOCAL bool declaredByOther(qore_program_id_t pgm_id) const;

    //! Orders a read of saved_val after a read of saved_val_set
    /** setRuntimeValue() writes the value before a release fence and the flags after it, so a thread that has
        seen the flags and then passes this acquire fence also sees the value they describe.
    */
    DLLLOCAL static void acquireRuntimeValue() {
        std::atomic_thread_fence(std::memory_order_acquire);
    }

    // Follows a chain of RuntimeConstantRefNode indirections (const A = B;
    // const B = ...) to the terminal stored value while preserving unresolved
    // AOT shells / external stubs as runtime references.
    DLLLOCAL static const QoreValue& resolveRtConstRef(const QoreValue& start);

    DLLLOCAL int parseResolveSignatureType(const QoreClass* cls);
    DLLLOCAL int parseResolveDeclaredType();
    DLLLOCAL int parseInit(ClassNs ptr);

    //! Initializes a delayed value once, optionally returning errors to a dependent constant's evaluation
    /** The value is published when it is complete.  In a parse commit, the first thread that gets here runs the
        initializer.  Another thread does not wait for it, as the initializer can wait for that thread: it gets the
        exception \c CONSTANT-INITIALIZATION-IN-PROGRESS.  The thread that runs the initializer gets
        \c RECURSIVE-CONSTANT-REFERENCE.

        An initializer that has not completed when the commit has ended (its thread was cancelled, for example) is run
        by the first read.  Threads that read the constant for the first time at the same
        time are independent of each other: each one runs the initializer, and all of them get the value that is
        complete first.

        An initializer that fails is not run again: the constant has no value, and the error is raised again by each read
        and by the commit of the parse, with the error code, the description and the location, but without the argument
        of the exception, which only the first report has.  A failure of the thread is no failure of the constant, and
        the next read runs the initializer again: a cancellation, a limit of the stack or of the sandbox, or any error
        after the thread had not enough stack for a type.

        @param runtime_xsink receives the errors; if it is nullptr, they are errors of the parse

        @return 0 if the constant is initialized, -1 in case of an error
    */
    DLLLOCAL int parseCommitRuntimeInit(ExceptionSink* runtime_xsink = nullptr);

    //! Marks a builtin constant whose value depends on the state of the running library
    /** The value of such a constant can differ between the process that parses code and the process that runs
        it: Qore::Option::HAVE_SIGNAL_HANDLING depends on the options the library was initialized with, and
        qcc compiles code that runs in other processes.  A reference to it therefore resolves to a
        RuntimeConstantRefNode naming this entry instead of to its value, so that neither the parser nor the IR
        lowering folds the value into the code, and the AOT writer serializes the reference by name
        (see getRuntimeDependentPath()), which the loading process resolves against its own constant.

        The value itself is unchanged, so evaluation, reflection, and parse defines read it as before.

        @param path the constant's fully-qualified path without a leading "::", as the AOT writer names
        constants (ex: "Qore::Option::HAVE_SIGNAL_HANDLING")
        @param compiled_define the value of the constant's parse define in code compiled ahead of time; see
        getParseDefineValue(); ownership is taken
    */
    DLLLOCAL void setRuntimeDependent(std::string path, QoreValue compiled_define, int64 domain);

    DLLLOCAL int64 getDomain() const { return domain; }
    DLLLOCAL bool runtimeAllowsDomain() const;
    DLLLOCAL bool checkRuntimeDomain(ExceptionSink* xsink) const;

    //! Returns the value the constant's parse define takes in a Program created in this process; borrowed
    /** Parse defines are decided when code is parsed, which for code compiled ahead of time is in the compiler.
        A runtime-dependent builtin's value there describes the compiler, not the processes the code will run
        in, so the compiler uses the value the constant was registered with for compiled code instead (see
        qore_aot_set_compiler_process()).
    */
    DLLLOCAL QoreValue getParseDefineValue() const;

    //! Returns the fully-qualified path of a runtime-dependent builtin constant, or nullptr
    DLLLOCAL const std::string* getRuntimeDependentPath() const {
        return runtime_dependent ? &runtime_dependent_path : nullptr;
    }

    //! Returns what a parse-time reference to this constant resolves to; the value is borrowed
    /** This is the value, except for a runtime-dependent builtin, where it is the shared reference node that
        evaluates the value when the code runs; see setRuntimeDependent().
    */
    DLLLOCAL QoreValue getParseValue(const QoreProgramLocation* consumer_loc) const;

    //! Releases the reference node of a runtime-dependent builtin
    DLLLOCAL void delRuntimeRef();

    DLLLOCAL QoreValue get(const QoreProgramLocation* loc, const QoreTypeInfo*& constantTypeInfo, ClassNs ptr) {
        if (in_init) {
            parse_error(*loc, "recursive constant reference found to constant '%s'", name.c_str());
            constantTypeInfo = nothingTypeInfo;
            return QoreValue();
        }

        if (!init && parseInit(ptr)) {
            constantTypeInfo = nothingTypeInfo;
            return QoreValue();
        }

        // AOT incremental dependency: record this constant's source file so a
        // `qcc -c -L` compile that folds the value still rebuilds when the
        // defining file changes (the folded literal leaves no trace in the
        // emitted `.qo`).  No-op unless an AOT dependency sink is active.
        qore_aot_note_referenced_decl(this->loc, loc);
        qore_aot_record_folded_constant_import(loc, this, ptr);

        constantTypeInfo = getParseTypeInfo();
        return getParseValue(loc);
    }

    DLLLOCAL const QoreProgramLocation* getLocation() const {
        return loc;
    }

    DLLLOCAL const char* getName() const {
        return name.c_str();
    }

    DLLLOCAL const std::string& getNameStr() const {
        return name;
    }

    DLLLOCAL bool isPublic() const {
        return pub;
    }

    //! Returns true if the constant is exported when the Program it belongs to is imported as a module
    /** A public constant the Program received by importing another module is not: a module exports only its own
        declarations and the modules it reexports.
    */
    DLLLOCAL bool isUserPublic() const {
        return pub && !builtin && !mod_imported;
    }

    //! Marks the constant as copied into its Program by importing a module
    DLLLOCAL void setModuleImported() {
        mod_imported = true;
    }

    DLLLOCAL bool isSystem() const {
        return builtin;
    }

    DLLLOCAL bool isUser() const {
        return !builtin;
    }

    DLLLOCAL ClassAccess getAccess() const {
        return access;
    }

    DLLLOCAL const char* getModuleName() const {
        return from_module.empty() ? nullptr : from_module.c_str();
    }

    //! Returns true if this constant had a delayed-eval init expression
    DLLLOCAL bool hasInitExpr() const {
        return has_init_expr;
    }

    //! Returns true if the initializer must produce a value, also when run from compiled code
    DLLLOCAL bool hasUntypedInit() const {
        return untyped_init;
    }

    //! Returns true if this constant has an explicit declared type
    DLLLOCAL bool hasExplicitType() const {
        return explicit_type;
    }

    //! Returns true for qcc --stub constants that are declarations only.
    DLLLOCAL bool isExternalStub() const {
        return external_stub;
    }

    //! Returns true when this constant's preserved init expression depends on a qcc --stub constant.
    DLLLOCAL bool isExternalStubDependent() const {
        return external_stub_dependent;
    }

    //! Converts this parse-time stub placeholder into a runtime-resolved declaration.
    DLLLOCAL void makeExternalStubDeclaration();

    //! Returns the preserved init expression (for AOT lowering); NOTHING if not preserved
    DLLLOCAL const QoreValue getInitExpr() const {
        return aot_init_expr;
    }

    //! Discard the preserved init expression (call after AOT lowering is complete)
    DLLLOCAL void discardInitExpr(ExceptionSink* xsink) {
        aot_init_expr.discard(xsink);
    }

protected:
    //! values replaced after other threads could read them; released with the entry (see retireValue())
    std::unique_ptr<std::vector<QoreValue>> rt_retired;

    QoreValue saved_val{};
    QoreValue aot_init_expr{};  //!< preserved init expression for AOT lowering
    //! compile-time value recorded by a preloaded `.qo` shell; see setAOTParseShellValue()
    QoreValue aot_parse_shell_value{};
    ClassAccess access;
    std::string from_module;

    //! the fully-qualified path of a runtime-dependent builtin constant; see setRuntimeDependent()
    std::string runtime_dependent_path;
    //! Functional domain required when the builtin constant is read
    int64 domain = 0;
    //! the reference a parse-time reference to a runtime-dependent builtin resolves to; owned by this entry
    RuntimeConstantRefNode* runtime_ref = nullptr;
    //! the parse define value of a runtime-dependent builtin in code compiled ahead of time
    QoreValue runtime_compiled_define{};

#ifdef DEBUG
    //! the value of dbg_live while the entry exists
    static constexpr uint64_t DbgLive = 0x436f6e7374456e74ULL;
    //! DbgLive while the entry exists: a reference that reads the entry after it was deleted fails an assertion
    //! (RuntimeConstantRefNode::assertLive()), also when its memory has not been reused (qore#8590); the last member,
    //! so that the allocator's bookkeeping in a freed block does not overwrite it
    uint64_t dbg_live = DbgLive;
#endif

    DLLLOCAL ~ConstantEntry() {
#ifdef DEBUG
        // a volatile store: it must not be removed as a store to an object that is being deleted
        *static_cast<volatile uint64_t*>(&dbg_live) = 0;
#endif
        assert(!rt_retired);
        assert(saved_val.isNothing());
        assert(aot_init_expr.isNothing());
        assert(aot_parse_shell_value.isNothing());
        assert(val.isNothing());
        // free the deferred declared type if parseInit() never ran (e.g. a parse error aborted the commit)
        delete parseTypeInfo;
    }

    DLLLOCAL void del(ExceptionSink* xsink);
    DLLLOCAL void del(QoreListNode& l);

    //! Appends this entry's value to \a l, leaving the entry as it is, if the caller holds its last reference
    /** For the teardown of a Program, which finds the objects that its constants hold before it releases its variables
        (qore#8590); see qore_program_private::waitForTerminationAndClear().
    */
    DLLLOCAL void collectValue(std::vector<QoreValue>& l);

    //! The lock that orders runtime changes to this entry's value with copies of it; a leaf lock
    /** Nothing else is acquired while it is held and no Qore code runs under it: a value it replaces is retired,
        not released, so no destructor can run.  Entries share a fixed set of locks by address.
    */
    DLLLOCAL std::mutex& runtimeValueLock() const;

    //! Keeps a value that other threads may be reading alive until the entry is deleted; the value lock is held
    /** Readers that follow a constant reference to its stored value (resolveRtConstRef(), getValue(),
        ConstantList::getInfo(), RuntimeConstantRefNode) take no lock and no reference of their own before they
        read it, so a value they can see must not be freed while the entry exists.  A value is replaced at most
        twice in an entry's life: once when it is stored and once when its references are resolved.
    */
    DLLLOCAL void retireValue(QoreValue& v);

private:
    QORE_DEBUG_LIVE_COUNTER(QDLT_CONSTANT);
};

class ConstantEntryInitHelper {
protected:
    ConstantEntry &ce;

public:
    DLLLOCAL ConstantEntryInitHelper(ConstantEntry& n_ce) : ce(n_ce) {
        assert(!ce.in_init);
        assert(!ce.init);
        ce.in_init = true;
        // mark that we are folding a constant value so callee bodies are not eagerly parse-initialized at
        // call sites reached from this constant's initializer (see qore_constant_init_depth)
        ++qore_constant_init_depth;
        //printd(5, "ConstantEntryInitHelper::ConstantEntryInitHelper() '%s'\n", ce.getName());
    }

    DLLLOCAL ~ConstantEntryInitHelper() {
        assert(qore_constant_init_depth > 0);
        --qore_constant_init_depth;
        ce.in_init = false;
        ce.init = true;
        // the value is finished here, and so is every constant this one's initializer read: that is what
        // makes the sequence a topological order of the folding relation rather than of the source text
        ce.init_seq = qore_next_constant_init_seq();
        //printd(5, "ConstantEntryInitHelper::~ConstantEntryInitHelper() '%s'\n", ce.getName());
    }
};

//! The redeclarations of public constants of other modules that a parse makes in an imported namespace (qore#9159)
/** The constant of the namespace is kept in place of each, and each is compared with it once the constants are
    initialized (qore_ns_private::parseCheckConstantRedeclarations()); the list holds a reference to each entry, which
    it releases when it is cleared or destroyed
*/
class ConstantRedeclarationList {
public:
    DLLLOCAL ConstantRedeclarationList() = default;
    ConstantRedeclarationList(const ConstantRedeclarationList&) = delete;
    ConstantRedeclarationList& operator=(const ConstantRedeclarationList&) = delete;

    DLLLOCAL ~ConstantRedeclarationList() {
        // the redeclarations of a parse that was neither initialized nor rolled back; their values are parse
        // expressions or plain values, which release no object
        clear(nullptr);
    }

    //! Makes room for one more redeclaration, so that add() cannot fail
    DLLLOCAL void reserveOne() {
        if (entries.size() == entries.capacity()) {
            entries.reserve(entries.empty() ? 4 : entries.size() * 2);
        }
    }

    //! Takes the reference of the caller to the entry; reserveOne() must have been called first
    DLLLOCAL void add(ConstantEntry* ce) {
        assert(ce);
        assert(entries.size() < entries.capacity());
        entries.push_back(ce);
    }

    //! Releases the redeclarations
    DLLLOCAL void clear(ExceptionSink* xsink) {
        // the list is emptied first, so that it does not refer to an entry that is released
        std::vector<ConstantEntry*> old;
        old.swap(entries);
        for (ConstantEntry* ce : old) {
            ce->deref(xsink);
        }
    }

    //! Moves the redeclarations with their references to \a removed
    DLLLOCAL void takeAll(std::vector<ConstantEntry*>& removed) {
        removed.insert(removed.end(), entries.begin(), entries.end());
        entries.clear();
    }

    DLLLOCAL bool empty() const {
        return entries.empty();
    }

    DLLLOCAL std::vector<ConstantEntry*>::const_iterator begin() const {
        return entries.begin();
    }

    DLLLOCAL std::vector<ConstantEntry*>::const_iterator end() const {
        return entries.end();
    }

private:
    std::vector<ConstantEntry*> entries;
};

// we use a vector map as the number of constants is generally relatively small
// and lookups are only performed during parsing
#include <qore/vector_map>
#include "qore/intern/xxhash.h"
#include <unordered_map>

//! The name map of a ConstantList: a vector map, with a name index for lists with many constants
/** The vector keeps the order of the constants (it is the only thing that is iterated), and the index maps a name to
    the position of its constant in the vector, so that a lookup in a list with many constants (the builtin namespaces
    have hundreds) is not a linear scan.  The index is built and kept only by the functions that change the map, which
    run under the parse lock, never by a lookup, so that lookups never write, as before.  Every erase drops the index
    (the run-time merge ConstantList::assimilate(ConstantList&) and the rollback of a failed parse
    ConstantList::parseTake() erase), and the lookups scan the vector until the next append rebuilds it.  A failure
    to allocate the index leaves the map with no index, not inconsistent.

    The key of a value is the name inside its ConstantEntry, which must live as long as the value is in the map.  The
    class hides the lookup and the changes of vector_map_t with its own (they are not virtual): do not use a cnemap_t
    through a vector_map_t reference or pointer, which would change or search the vector behind the index.
*/
class cnemap_t : public vector_map_t<const char*, ConstantEntry*> {
public:
    typedef vector_map_t<const char*, ConstantEntry*> base_t;

    //! the size from which the map keeps an index
    static constexpr size_t IndexMinSize = 16;

    DLLLOCAL iterator find(const char* key) {
        assert(!index_valid || index.size() <= size());
        if (index_valid) {
            auto i = index.find(key);
            return i == index.end() ? end() : begin() + i->second;
        }
        return base_t::find(key);
    }

    DLLLOCAL const_iterator find(const char* key) const {
        assert(!index_valid || index.size() <= size());
        if (index_valid) {
            auto i = index.find(key);
            return i == index.end() ? end() : begin() + i->second;
        }
        return base_t::find(key);
    }

    DLLLOCAL iterator lower_bound(const char* key) {
        return find(key);
    }

    DLLLOCAL const_iterator lower_bound(const char* key) const {
        return find(key);
    }

    DLLLOCAL void clear() {
        dropIndex();
        base_t::clear();
    }

    //! Erases the value at \a i
    /** The index is dropped, as the positions of the values after \a i shift, and the next append rebuilds it.  The
        function does not read the key of the value.
    */
    DLLLOCAL void erase(iterator i) {
        dropIndex();
        base_t::erase(i);
    }

    //! Swaps the values and their indexes; the positions in the indexes stay valid
    DLLLOCAL void swap(cnemap_t& other) noexcept {
        base_t::swap(other);
        index.swap(other.index);
        std::swap(index_valid, other.index_valid);
    }

    //! Appends a value whose key is known not to exist in the map
    DLLLOCAL iterator append(value_type vt) {
        iterator i = base_t::append(std::move(vt));
        indexAppended(i);
        return i;
    }

    DLLLOCAL iterator insert(iterator /*hint*/, value_type vt) {
        return insert(vt).first;
    }

    DLLLOCAL std::pair<iterator, bool> insert(value_type vt) {
        iterator i = find(vt.first);
        if (i != end()) {
            i->second = vt.second;
            return std::pair<iterator, bool>(i, false);
        }
        return std::pair<iterator, bool>(append(std::move(vt)), true);
    }

    //! Returns the entry of \a key; appends a value with a null entry if the map has none (as vector_map_t does)
    DLLLOCAL ConstantEntry*& operator[](const char* key) {
        iterator i = find(key);
        if (i == end()) {
            i = append(value_type(key, nullptr));
        }
        return i->second;
    }

private:
    // the keys point into the names of the entries, which live as long as the entries, as the keys of the vector do
    typedef std::unordered_map<const char*, size_t, qore_hash_str, eqstr> index_t;

    DLLLOCAL void dropIndex() noexcept {
        if (index_valid || !index.empty()) {
            // swapped with an empty map, so that the memory of the buckets is released too
            index_t().swap(index);
            index_valid = false;
        }
    }

    // called after an append; keeps the index up to date, or builds it when the map has become large enough
    DLLLOCAL void indexAppended(iterator i) noexcept {
        try {
            if (index_valid) {
                assert(index.size() <= size());
                // an existing key keeps the first position, as a scan does
                index.emplace(i->first, static_cast<size_t>(i - begin()));
            } else if (size() >= IndexMinSize) {
                index_t idx;
                idx.reserve(size() * 2);
                size_t pos = 0;
                for (const auto& e : *this) {
                    idx.emplace(e.first, pos++);
                }
                index.swap(idx);
                index_valid = true;
            }
        } catch (...) {
            // out of memory: the lookups scan the vector
            dropIndex();
        }
    }

    index_t index;
    bool index_valid = false;
};
/*
#ifdef HAVE_QORE_HASH_MAP
//#warning compiling with hash_map
#include <qore/hash_map_include.h>
#include "qore/intern/xxhash.h"

typedef HASH_MAP<const char*, ConstantEntry*, qore_hash_str, eqstr> cnemap_t;
#else
#include <map>
typedef std::map<const char*, ConstantEntry*, ltstr> cnemap_t;
#endif
*/

class ConstantList {
    friend class ConstantListIterator;
    friend class ConstConstantListIterator;

private:
    // not implemented
    DLLLOCAL ConstantList& operator=(const ConstantList&);

    DLLLOCAL void clearIntern(ExceptionSink* xsink);

    //! The commit of a parse initializes the constants from this index on (parseCommitRuntimeInit())
    /** Those before it were there when the list was copied, or an earlier commit has initialized them
    */
    size_t runtime_init_hwm = 0;

    //! The names of the public constants that the Program inherited or imported and that its own source declares too
    /** The Program exports them as its own declarations (qore#8948).  The entries themselves are not changed: the
        entry of an inherited constant is shared with the Program that it was inherited from.
    */
    std::vector<std::string> exported_inherited;

    //! The public user constants that the list copied from the list of another Program's namespace, sorted
    /** A Program that inherited them from its parent does not export them, as it does not export the classes that it
        inherited, unless its own source declares them too (\c exported_inherited, qore#8994).  The entries themselves
        are not changed, as they are shared with the Program that they were inherited from.  The list holds a reference
        to each entry, so a pointer stays valid while the entry is in the list; it is removed with the entry
        (clear(), clearIntern(), parseTake(), and assimilate(ConstantList&), which moves an entry with its marking),
        so that it never refers to another entry allocated at the same address.
    */
    std::vector<const ConstantEntry*> inherited;

protected:
    // the object that owns the list (either a class or a namespace)
    ClassNs ptr;

public:
    vector_map_t<std::string, ConstantEntry*> new_cnemap;
    cnemap_t cnemap;

    DLLLOCAL ~ConstantList();

    DLLLOCAL ConstantList(ClassNs p) : ptr(p) {
        //printd(5, "ConstantList::ConstantList() this: %p cls: %p ns: %p\n", this, ptr.getClass(), ptr.getNs());
    }

    DLLLOCAL ConstantList(const ConstantList& old, const QoreParseOptions& po, ClassNs p);

    //! Adds an already-initialized builtin constant; do not delete the object returned by this function
    /** @param loc where the constant is declared; nullptr for a constant with no source (\c loc_builtin).  A
        constant synthesized from a user declaration -- an enum's members -- passes that declaration's location,
        because a compile that folds the constant records its provider from it
    */
    DLLLOCAL cnemap_t::iterator add(const char* name, QoreValue val, const QoreTypeInfo* typeInfo = nullptr,
            ClassAccess access = Public, const QoreProgramLocation* loc = nullptr);

    //! Creates a parsed entry for insertion or deferred comparison. The caller takes the reference.
    DLLLOCAL static ConstantEntry* parseCreateEntry(const QoreProgramLocation* loc, const char* name, QoreValue val,
            const QoreTypeInfo* typeInfo, bool pub, ClassAccess access, QoreParseTypeInfo* parseTypeInfo);

    DLLLOCAL cnemap_t::iterator parseAdd(const QoreProgramLocation* loc, const char* name, QoreValue val,
            const QoreTypeInfo* typeInfo = nullptr, bool pub = false, ClassAccess access = Public,
            QoreParseTypeInfo* parseTypeInfo = nullptr);

    //! Add a pre-created ConstantEntry (takes ownership)
    /** Uses ce->getName() as the key — which returns a pointer into the
        ConstantEntry's own std::string storage — so the key remains stable
        for the lifetime of the entry. The deserializer-supplied `name`
        pointer must NOT be used here: it points into the AOT binary
        reader's string pool, which is freed when the deserializer is
        destroyed (end of qore_aot_module_init_v3), leaving dangling keys
        that cause find() to fail while iteration still works.
    */
    DLLLOCAL void addEntry(const char* /*name*/, ConstantEntry* ce) {
        cnemap.insert(cnemap_t::value_type(ce->getName(), ce));
    }

    DLLLOCAL ConstantEntry* findEntry(const char* name);

    DLLLOCAL const ConstantEntry* findEntry(const char* name) const;

    DLLLOCAL QoreValue find(const char* name, const QoreTypeInfo*& constantTypeInfo, ClassAccess& access,
            bool& found, const QoreProgramLocation* consumer_loc = nullptr);

    DLLLOCAL QoreValue find(const char* name, const QoreTypeInfo*& constantTypeInfo, bool& found,
            const QoreProgramLocation* consumer_loc = nullptr) {
        ClassAccess access;
        return find(name, constantTypeInfo, access, found, consumer_loc);
    }

    DLLLOCAL bool inList(const char* name) const;
    DLLLOCAL bool inList(const std::string& name) const;
    //DLLLOCAL ConstantList *copy();

    //! Merges the constants of a namespace that is added at run time (qore_ns_private::runtimeAssimilate())
    /** No parse is running: a constant that the list already has is not added, but left in \a n, and no parse error
        is raised (qore#7530)
    */
    DLLLOCAL void assimilate(ConstantList& n);

    //! Moves the constants that a parse declares in a namespace to the list, with duplicate checking
    /** A public constant that an imported namespace inherited from the parent Program and that the parse declares
        again as public is kept; it is exported by the Program from then on, as its own declaration (qore#8948)

        @param n the list of the constants declared
        @param type the kind of the owner of the list, for errors
        @param name the name of the owner of the list, for errors
        @param pending_names the names of the constants added, for the rollback of the parse
        @param pending_exports the names of the inherited constants that are exported from then on, for the rollback
        of the parse
    */
    DLLLOCAL void assimilate(ConstantList& n, const char* type, const char* name,
        std::vector<std::string>* pending_names = nullptr, std::vector<std::string>* pending_exports = nullptr);

    //! Sets whether a public constant of the list that the Program inherited or imported is exported by the Program
    /** @param name the name of the constant
        @param exported true if the Program exports the constant as its own declaration

        @return true if the setting was changed
    */
    DLLLOCAL bool setInheritedExported(const char* name, bool exported);

    //! Returns true if the constant of the list is exported when the Program it belongs to is imported as a module
    /** An inherited constant is exported only when the Program's own source declares it too (qore#8948, qore#8994)
    */
    DLLLOCAL bool isUserPublic(const ConstantEntry& ce) const {
        if (ce.isUserPublic() && (inherited.empty() || findInherited(&ce) == inherited.end())) {
            return true;
        }
        return !exported_inherited.empty() && ce.isPublic() && !ce.isSystem() && isInheritedExported(ce.getName());
    }

    //! Adds copies of the exported constants of \a src that neither this list nor \a target has (qore#9292)
    /** Used by the merge of a module's namespace, which makes the copies in a list of its own and moves them to
        \a target, the list of the importing Program's namespace, once everything that it adds is made (see
        QoreNamespaceMerge).  There is no cancellation check, as a merge that stopped here would add only a part of the
        module's constants
    */
    DLLLOCAL void mergeUserPublic(const ConstantList& src, const ConstantList& target);

    //! Makes room for the constants of \a merged, so that takeMerged() cannot fail; can throw std::bad_alloc
    DLLLOCAL void reserveMerged(const ConstantList& merged);

    //! Moves the constants of \a merged, none of which the list has, to the list; reserveMerged() must have been called
    DLLLOCAL void takeMerged(ConstantList& merged) noexcept;

    DLLLOCAL int importSystemConstants(const ConstantList& src, ExceptionSink* xsink);

    // add a constant to a list with duplicate checking (pub & priv + pending)
    DLLLOCAL void parseAdd(const QoreProgramLocation* loc, const std::string& name, QoreValue val, ClassAccess access,
            const char* cname, const QoreTypeInfo* typeInfo = nullptr, QoreParseTypeInfo* parseTypeInfo = nullptr);

    DLLLOCAL int parseInit();
    //! Runs the initializers of the constants that the Program whose parse is committed declares
    /** A constant that another Program declares is left to its first read: that of a class of the parent, which a child
        Program shares with it, or a copied one that has not been initialized yet.  A constant of code that is not
        committed yet, which an initializer has parsed, is left to the commit of that code.

        @return 0 for OK, -1 if an initializer failed; the error is added to the parse
    */
    DLLLOCAL int parseCommitRuntimeInit();

    //! Returns true if parseCommitRuntimeInit() leaves constants to their first read and has none to initialize
    /** The commit of the Program that declares them can still have to initialize them
    */
    DLLLOCAL bool onlyOthersToInit() const;

    DLLLOCAL QoreHashNode* getInfo();
    DLLLOCAL void parseDeleteAll();
    DLLLOCAL void clear(ConstantReleaseList& l);
    //! Appends the values of the constants whose entries the caller holds last to \a l, leaving them (qore#8590)
    DLLLOCAL void collectValues(std::vector<QoreValue>& l) const;
    DLLLOCAL void deleteAll(ExceptionSink* xsink);
    DLLLOCAL void reset();
    //! Takes a constant out of the list, if the list has it, and adds it with its reference to \a removed
    DLLLOCAL void parseTake(const char* name, std::vector<ConstantEntry*>& removed);

    DLLLOCAL bool empty() const {
        return cnemap.empty();
    }

    DLLLOCAL size_t size() const {
        return cnemap.size();
    }

    DLLLOCAL cnemap_t::iterator end() {
        return cnemap.end();
    }

    DLLLOCAL cnemap_t::const_iterator end() const {
        return cnemap.end();
    }

    DLLLOCAL void setAccess(ClassAccess access) {
        for (auto& i : cnemap)
            i.second->access = access;
    }

private:
    //! Appends a new entry, whose name the list does not have, and which is released if it cannot be added
    DLLLOCAL cnemap_t::iterator addNew(ConstantEntry* ce);

    //! Returns true if the inherited constant with the given name is exported as the Program's own declaration
    DLLLOCAL bool isInheritedExported(const char* name) const;

    //! Returns the position of the given entry in \c inherited, or its end if the list did not inherit the entry
    DLLLOCAL std::vector<const ConstantEntry*>::const_iterator findInherited(const ConstantEntry* ce) const;

public:
    //! Returns the number of the inherited constants of the list that it does not export (for tests, qore#8994)
    DLLLOCAL size_t getInheritedCount() const {
        return inherited.size();
    }
};

class ConstantListIterator {
protected:
    const ConstantList& list;
    cnemap_t& cl;
    cnemap_t::iterator i;

public:
    DLLLOCAL ConstantListIterator(ConstantList& n_cl) : list(n_cl), cl(n_cl.cnemap), i(cl.end()) {
    }

    DLLLOCAL bool next() {
        if (i == cl.end()) {
            i = cl.begin();
        } else {
            ++i;
        }
        return i != cl.end();
    }

    DLLLOCAL const std::string& getName() const {
        return i->second->getNameStr();
    }

    DLLLOCAL QoreValue getValue() const {
        return i->second->val;
    }

    DLLLOCAL ConstantEntry* getEntry() const {
        return i->second;
    }

    DLLLOCAL ClassAccess getAccess() const {
        return i->second->getAccess();
    }

    DLLLOCAL bool isPublic() const {
        return i->second->isPublic();
    }

    DLLLOCAL bool isUserPublic() const {
        return list.isUserPublic(*i->second);
    }
};

class ConstConstantListIterator {
protected:
    const ConstantList& list;
    const cnemap_t& cl;
    cnemap_t::const_iterator i;

public:
    DLLLOCAL ConstConstantListIterator(const ConstantList& n_cl) : list(n_cl), cl(n_cl.cnemap), i(cl.end()) {
    }

    DLLLOCAL bool next() {
        if (i == cl.end())
            i = cl.begin();
        else
            ++i;
        return i != cl.end();
    }

    DLLLOCAL const std::string& getName() const {
        return i->second->getNameStr();
    }

    DLLLOCAL const QoreValue getValue() const {
        return i->second->val;
    }

    DLLLOCAL const ConstantEntry* getEntry() const {
        return i->second;
    }

    DLLLOCAL bool isPublic() const {
        return i->second->isPublic();
    }

    DLLLOCAL bool isUserPublic() const {
        return list.isUserPublic(*i->second);
    }
};

class RuntimeConstantRefNode : public ParseNode {
protected:
    ConstantEntry* ce;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
        parse_context.typeInfo = ce->getParseTypeInfo();
        if (ce->external_stub) {
            parse_context.external_stub_constant_ref = true;
        }
        // a reference to a constant whose value is computed by user code that has not run yet is a use of that user
        // code (qore#9207): a reference from the value of a member of an enum would run it while the Program is
        // parsed
        if (ce->hasDelayedInit() && !ce->user_code.empty() && parse_context.user_code
            && parse_context.user_code->empty()) {
            parse_context.recordUserCode("references constant", ce->getName());
            parse_context.user_code->append(", whose initialization expression ");
            parse_context.user_code->append(ce->user_code);
        }
        // a constant whose value is a call reference, a closure or an object of a user class gives the value access to
        // user code that the member of an enum cannot enter (qore#9207); a delayed constant has no value yet
        if (parse_context.user_code && parse_context.user_code->empty()
                && (!ce->hasDelayedInit() || ce->saved_val_set)) {
            ValueHolder value(ce->getAOTOwnershipValue(), nullptr);
            if (const char* access = qore_value_user_code_access(*value)) {
                parse_context.recordUserCode("references constant", ce->getName());
                parse_context.user_code->append(", whose value is ");
                parse_context.user_code->append(access);
            }
        }
        return 0;
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return ce->getParseTypeInfo();
    }

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
        assertLive();
        if (ce->getDomain() && !ce->checkRuntimeDomain(xsink)) {
            return QoreValue();
        }
        // A forward read must commit the dependency's value before returning it. Evaluating its saved
        // expression inline would construct a second object when the normal constant sweep reaches it,
        // leaving aliases and containing constants attached to a different object.
        // An initializer that is running raises an error: in this thread it is a genuine runtime constant-value cycle,
        // typically via a function/method body that reads the constant, which the parse-time detector cannot see.
        if (ce->hasDelayedInit() && ce->parseCommitRuntimeInit(xsink)) [[unlikely]] {
            return QoreValue();
        }
        // For constants still undergoing delayed init (parseCommitRuntimeInit
        // path), ce->saved_val holds the committed value. For normal/builtin
        // constants (e.g. Reflection::IntType), only ce->val is populated and
        // saved_val remains empty — fall back to evaluating ce->val in that
        // case so AOT init functions referencing builtin constants get the
        // correct value instead of NOTHING.
        if (ce->saved_val_set) {
            // the value was written before the flag; see ConstantEntry::setRuntimeValue()
            ConstantEntry::acquireRuntimeValue();
            // the value is shared by every later read, including aliases and references stored inside other constants
            return ce->saved_val.eval(needs_deref, xsink);
        }
        // A `.qo` preloaded as a declaration shell records the value its provider computed for a pending
        // constant, so a parse resolving against shells evaluates an initializer that reads it exactly as a
        // whole-group parse does.  hasAOTParseShellValue() is false at runtime, where the init function is
        // still the only source of the value.
        if (ce->hasAOTParseShellValue()) {
            return ce->aot_parse_shell_value.eval(needs_deref, xsink);
        }
        // AOT pending shell: ce->val is a self-referential RuntimeConstantRefNode
        // set up by QoreAOTBinaryDeserializer::deserializeConstants so sibling
        // `.qo` references defer to runtime.  Evaluating ce->val here would
        // re-enter evalImpl → infinite recursion → stack overflow.  The
        // legitimate consumer is post-init-func dispatch (saved_val populated,
        // handled above); any other eval path is a programmer error (typically
        // parse-time fold of an unpopulated pending constant) and must raise
        // rather than loop.
        if (ce->released) {
            return QoreValue();
        }
        if (ce->external_stub) {
            xsink->raiseException("EXTERNAL-STUB-CONSTANT",
                "cannot evaluate external stub constant '%s'; the runtime host "
                "must inject this constant before loading AOT code that references it",
                ce->getName());
            return QoreValue();
        }
        if (ce->aot_shell_pending || !ce->hasValue()) {
            // The initializer that module load could not run is run here, from the first read; this is what
            // keeps AOT constant initialization independent of module load order.
            int rc = runPendingInit(xsink);
            if (rc < 0) {
                return QoreValue();
            }
            if (rc > 0) {
                return evalImpl(needs_deref, xsink);
            }
            raisePendingError(xsink, "evaluate");
            return QoreValue();
        }
        return ce->val.eval(needs_deref, xsink);
    }

    //! Runs the deferred AOT initializer for an unpopulated constant
    /** @return 1 if the constant now has a value, 0 if there was nothing to run, -1 on failure (\a xsink set)
    */
    DLLLOCAL int runPendingInit(ExceptionSink* xsink) const {
        if (!ce->aot_pending_init) {
            return 0;
        }
        return qore_aot_run_pending_constant_init(ce, xsink);
    }

    //! Reports an unpopulated AOT constant, including the module-load failure that left it unpopulated
    DLLLOCAL void raisePendingError(ExceptionSink* xsink, const char* action) const {
        std::string cause = qore_aot_get_pending_constant_error(ce);
        if (cause.empty()) {
            xsink->raiseException("AOT-PENDING-CONSTANT",
                "cannot %s AOT-deserialized constant '%s' before its "
                "__const_init function has populated the value",
                action, ce->getName());
            return;
        }
        xsink->raiseException("AOT-PENDING-CONSTANT",
            "cannot %s AOT-deserialized constant '%s'; its __const_init function failed: %s",
            action, ce->getName(), cause.c_str());
    }

    DLLLOCAL ~RuntimeConstantRefNode() {
    }

    //! a debug build checks that the entry still exists when the reference is read (qore#8590)
    DLLLOCAL void assertLive() const {
        assert(ce->dbg_live == ConstantEntry::DbgLive);
    }

public:
    DLLLOCAL RuntimeConstantRefNode(const QoreProgramLocation* loc, ConstantEntry* n_ce) : ParseNode(loc,
            NT_RTCONSTREF, true, false), ce(n_ce) {
        assert(ce->hasValue());
        assert(!ce->aot_shell_pending);
    }

    //! Constructor for AOT deferred evaluation — saved_val may not be set yet
    /** The init function will populate saved_val via setRuntimeValue() before
        evalImpl() is called at runtime.
    */
    DLLLOCAL RuntimeConstantRefNode(const QoreProgramLocation* loc, ConstantEntry* n_ce, bool aot_deferred)
            : ParseNode(loc, NT_RTCONSTREF, true, false), ce(n_ce) {
    }

    DLLLOCAL ConstantEntry* getConstantEntry() const {
        return ce;
    }

    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
        assertLive();
        if (ce->hasDelayedInit()) {
            // the expression, with a reference, as the initializer can finish in another thread
            ValueHolder expr(ce->getAOTOwnershipValue(), nullptr);
            return expr->getAsString(str, foff, xsink);
        }
        if (ce->saved_val_set) {
            ConstantEntry::acquireRuntimeValue();
            return ce->saved_val.getAsString(str, foff, xsink);
        }
        if (ce->hasAOTParseShellValue()) {
            return ce->aot_parse_shell_value.getAsString(str, foff, xsink);
        }
        if (ce->released) {
            return 0;
        }
        if (ce->external_stub) {
            xsink->raiseException("EXTERNAL-STUB-CONSTANT",
                "cannot convert external stub constant '%s' to a string; the runtime host "
                "must inject this constant before loading AOT code that references it",
                ce->getName());
            return -1;
        }
        if (ce->aot_shell_pending || !ce->hasValue()) {
            int rc = runPendingInit(xsink);
            if (rc < 0) {
                return -1;
            }
            if (rc > 0) {
                return getAsString(str, foff, xsink);
            }
            raisePendingError(xsink, "convert");
            return -1;
        }
        return ce->val.getAsString(str, foff, xsink);
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const {
        assertLive();
        if (ce->hasDelayedInit()) {
            // a new string, as the expression can be released when this returns
            std::unique_ptr<QoreString> str(new QoreString);
            getAsString(*str, foff, xsink);
            del = true;
            return str.release();
        }
        if (ce->saved_val_set) {
            ConstantEntry::acquireRuntimeValue();
            return ce->saved_val.getAsString(del, foff, xsink);
        }
        if (ce->hasAOTParseShellValue()) {
            return ce->aot_parse_shell_value.getAsString(del, foff, xsink);
        }
        if (ce->released) {
            del = true;
            return new QoreString;
        }
        if (ce->external_stub) {
            xsink->raiseException("EXTERNAL-STUB-CONSTANT",
                "cannot convert external stub constant '%s' to a string; the runtime host "
                "must inject this constant before loading AOT code that references it",
                ce->getName());
            del = false;
            return nullptr;
        }
        if (ce->aot_shell_pending || !ce->hasValue()) {
            int rc = runPendingInit(xsink);
            if (rc < 0) {
                del = false;
                return nullptr;
            }
            if (rc > 0) {
                return getAsString(del, foff, xsink);
            }
            raisePendingError(xsink, "convert");
            del = false;
            return nullptr;
        }
        return ce->val.getAsString(del, foff, xsink);
    }

    DLLLOCAL virtual const char* getTypeName() const {
        if (ce->hasDelayedInit()) {
            ValueHolder expr(ce->getAOTOwnershipValue(), nullptr);
            return expr->getTypeName();
        }
        if (ce->saved_val_set) {
            ConstantEntry::acquireRuntimeValue();
            return ce->saved_val.getTypeName();
        }
        if (ce->external_stub || ce->aot_shell_pending || !ce->hasValue()) {
            return QoreTypeInfo::getName(ce->getParseTypeInfo());
        }
        return ce->val.getTypeName();
    }
};

//! Returns the node as a RuntimeConstantRefNode if it is one, otherwise nullptr
/** The same result as dynamic_cast<const RuntimeConstantRefNode*>(), from the node type: every
    RuntimeConstantRefNode, including the AOT constant path subclass, has NT_RTCONSTREF, and no other node has it.
    A dynamic_cast searches the class hierarchy with string comparisons of the type names, which is too slow for
    a constant read.
*/
DLLLOCAL inline const RuntimeConstantRefNode* qore_get_runtime_constant_ref_node(const AbstractQoreNode* n) {
    const RuntimeConstantRefNode* rv = (n && n->getType() == NT_RTCONSTREF)
        ? static_cast<const RuntimeConstantRefNode*>(n)
        : nullptr;
    assert(rv == dynamic_cast<const RuntimeConstantRefNode*>(n));
    return rv;
}

#endif // _QORE_CONSTANTLIST_H
