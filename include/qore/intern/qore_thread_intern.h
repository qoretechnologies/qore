/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_thread_intern.h

    POSIX thread library for Qore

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

#ifndef _QORE_QORE_THREAD_INTERN_H
#define _QORE_QORE_THREAD_INTERN_H

class RuntimeConfig;

#include <chrono>
#include <condition_variable>
#include <atomic>
#include <functional>
#include <vector>
#include <utility>
#include <set>
#include <map>
#include <optional>
#include <unordered_map>
#include <memory>
#include <mutex>
#include <new>
#include <string>

#include "qore/intern/QoreSandboxLimits.h"
#include "qore/intern/QoreTypeOwner.h"
#include "qore/QoreSandboxManager.h"
#include "qore/intern/QoreChainOrigin.h"

#ifndef QORE_THREAD_STACK_SIZE
#define QORE_THREAD_STACK_SIZE 1024*512
#endif

// the values here are subject to change and come from purely empirical testing
#ifndef QORE_STACK_GUARD
// Fallback only; platform-specific headers (macros-x86_64.h, macros-aarch64.h,
// etc.) should define QORE_STACK_GUARD before this header is included.
// The guard must be larger than the thread startup overhead (stack consumed
// between the actual thread stack top and ThreadData::stack_start initialization).
#define QORE_STACK_GUARD (1024 * 8)
#endif // QORE_STACK_GUARD

//! Returns the parse stack reserve of a thread that can use the given stack above its stack limit
/** A quarter of the stack, at most QORE_PARSE_STACK_RESERVE, and at least QORE_PARSE_STACK_MIN_RESERVE and what the
    stack guard lacks of QORE_PARSE_STACK_MIN_MARGIN.  The stack guard below the stack limit (QORE_STACK_GUARD), which
    is the same in every thread, keeps the thread from overflowing its stack: the native code that runs past the limit
    before a check stops it needs the same stack in every thread.  The reserve makes a parse stop with its parse error
    before the stack that it uses between two of its checks reaches the limit, so a smaller thread has a smaller one:
    a fixed reserve as large as the largest one left a thread whose stack was not larger than the guard and that
    reserve together (144KB on x86_64 and aarch64), such as a thread with musl's default stack size of 128KB, no stack
    to parse any code (qore#8032).  Where the guard is small (ppc64, sparc, parisc), the reserve is the largest one, so
    that the native code between two checks of a parse has QORE_PARSE_STACK_MIN_MARGIN below the position where the
    parse stops in every thread

    @param usable the stack in bytes that the thread can use above its stack limit (see
    ThreadData::setStackReserves())
*/
constexpr size_t qore_parse_stack_reserve(size_t usable) {
    size_t floor = QORE_STACK_GUARD < QORE_PARSE_STACK_MIN_MARGIN - QORE_PARSE_STACK_MIN_RESERVE
        ? QORE_PARSE_STACK_MIN_MARGIN - QORE_STACK_GUARD : QORE_PARSE_STACK_MIN_RESERVE;
    if (floor > QORE_PARSE_STACK_RESERVE) {
        floor = QORE_PARSE_STACK_RESERVE;
    }
    size_t reserve = usable / 4;
    if (reserve > QORE_PARSE_STACK_RESERVE) {
        return QORE_PARSE_STACK_RESERVE;
    }
    return reserve < floor ? floor : reserve;
}
static_assert(qore_parse_stack_reserve(0) >= QORE_PARSE_STACK_MIN_RESERVE);
static_assert(qore_parse_stack_reserve(SIZE_MAX) == QORE_PARSE_STACK_RESERVE);

// defined when libqore is built with AddressSanitizer (GCC defines __SANITIZE_ADDRESS__, clang has the feature test)
#ifndef QORE_ASAN_BUILD
#if defined(__SANITIZE_ADDRESS__)
#define QORE_ASAN_BUILD 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define QORE_ASAN_BUILD 1
#endif
#endif
#endif

//! Returns the IR lowering stack reserve of a thread that can use the given stack above its stack limit
/** A quarter of the stack, at most QORE_IR_LOWERING_STACK_RESERVE and at least QORE_IR_LOWERING_STACK_MIN_RESERVE.
    As with the parse stack reserve (see qore_parse_stack_reserve()), the stack guard below the stack limit keeps the
    thread from overflowing its stack; the reserve makes lowering stop before the stack that it uses between two of
    its checks reaches the limit.  A fixed reserve as large as the largest one left a thread whose stack was not
    larger than the guard and that reserve together (208KB on x86_64 and aarch64) no stack to lower any code
    (qore#8033).  With AddressSanitizer, whose frames are much larger, the reserve is always the largest one.

    @param usable the stack in bytes that the thread can use above its stack limit (see
    ThreadData::setStackReserves())
*/
constexpr size_t qore_ir_lowering_stack_reserve(size_t usable) {
#ifdef QORE_ASAN_BUILD
    return QORE_IR_LOWERING_STACK_RESERVE;
#else
    size_t reserve = usable / 4;
    if (reserve > QORE_IR_LOWERING_STACK_RESERVE) {
        return QORE_IR_LOWERING_STACK_RESERVE;
    }
    return reserve < QORE_IR_LOWERING_STACK_MIN_RESERVE ? QORE_IR_LOWERING_STACK_MIN_RESERVE : reserve;
#endif
}
static_assert(qore_ir_lowering_stack_reserve(0) >= QORE_IR_LOWERING_STACK_MIN_RESERVE);
static_assert(qore_ir_lowering_stack_reserve(SIZE_MAX) == QORE_IR_LOWERING_STACK_RESERVE);

//! Returns the stack that a call needs to lower a variant again after a lowering of it stopped for lack of stack
/** One and a half times the stack that the stopped lowering could use (see q_thread_ir_lowering_stack_budget()), and
    at least QORE_IR_LOWERING_RETRY_MIN_BUDGET more, so that a variant is lowered again only with substantially more
    stack: a function that is called at each level of a deep recursion as the recursion returns is lowered again a few
    times (about log1.5 of the stack over 16KB), not at each level (qore#8033).  A variant whose lowering stopped with
    more than two thirds of the most stack that any call of it has is not lowered again.  Never 0, which means that no
    lowering stopped

    @param budget the stack that the stopped lowering could use
*/
constexpr size_t qore_ir_lowering_retry_budget(size_t budget) {
    size_t step = budget / 2 < QORE_IR_LOWERING_RETRY_MIN_BUDGET ? QORE_IR_LOWERING_RETRY_MIN_BUDGET : budget / 2;
    return budget > SIZE_MAX - step ? SIZE_MAX : budget + step;
}
static_assert(qore_ir_lowering_retry_budget(0) == QORE_IR_LOWERING_RETRY_MIN_BUDGET);
static_assert(qore_ir_lowering_retry_budget(SIZE_MAX) == SIZE_MAX);
static_assert(qore_ir_lowering_retry_budget(1024 * 1024) == 1536 * 1024);

// the part of the stack guard that a destructor can use when it runs at the stack limit (see destructor_stack_floor)
#if defined(__x86_64) || defined(__aarch64__)
// measured (qore#6861): the call path of a destructor needs up to 6.5 KB (IR/JIT debug build; AST 3.1 KB, AOT 2.6 KB),
// so the destructor has about 25 KB for its body and the objects that it releases, and 48 KB of the guard (see
// QORE_STACK_GUARD in macros-x86_64.h and macros-aarch64.h) remain for raising STACK-LIMIT-EXCEEDED and the native
// frames of the functions that it calls; 28 KB if an exit block that has QORE_EXIT_BLOCK_STACK_STEP runs it (see
// QoreIRFrameCheck::getThreshold())
#define QORE_DESTRUCTOR_STACK_SLICE (32 * 1024)
#else
// none where it has not been measured: such a destructor fails with STACK-LIMIT-EXCEEDED, chained to the exception
// being raised
#define QORE_DESTRUCTOR_STACK_SLICE 0
#endif

class Operator;
class Context;
class CVNode;
class CallNode;
class CallStack;
class LocalVar;
class LocalVarValue;
class LVarSet;
class ClosureParseEnvironment;
class QoreClosureBase;
struct ClosureVarValue;
class VLock;
class ConstantEntry;
class qore_ns_private;
class qore_root_ns_private;
class qore_class_private;
class QoreTypeInfo;
class AbstractQoreFunctionVariant;
class AbstractQoreZoneInfo;
class ThreadProgramData;
struct ThreadLocalProgramData;
class qore_program_private;
class QoreAbstractModule;
class QoreRWLock;
class LoopContext;
class QoreSandboxManager;

DLLLOCAL extern Operator* OP_BACKGROUND;

class VNode;
class AbstractQoreZoneInfo;
class ThreadData;

struct ModuleContextNamespaceCommit {
    qore_ns_private* parent;
    qore_ns_private* nns;

    DLLLOCAL ModuleContextNamespaceCommit(qore_ns_private* n_parent, qore_ns_private* n_nns) : parent(n_parent), nns(n_nns) {
    }
};

typedef std::vector<ModuleContextNamespaceCommit> mcnl_t;

class ModuleContextNamespaceList : public mcnl_t {
private:
    // not implemented
    DLLLOCAL ModuleContextNamespaceList(const ModuleContextNamespaceList&);

public:
    DLLLOCAL ModuleContextNamespaceList() {
    }

    DLLLOCAL ~ModuleContextNamespaceList() {
        assert(empty());
    }

    DLLLOCAL void clear();
};

struct ModuleContextFunctionCommit {
    qore_ns_private* parent;
    const char* name;
    AbstractQoreFunctionVariant* v;

    DLLLOCAL ModuleContextFunctionCommit(qore_ns_private* n_parent, const char* n_name, AbstractQoreFunctionVariant* n_v) : parent(n_parent), name(n_name), v(n_v) {
    }
};

typedef std::vector<ModuleContextFunctionCommit> mcfl_t;

class ModuleContextFunctionList : public mcfl_t {
private:
    // not implemented
    DLLLOCAL ModuleContextFunctionList(const ModuleContextFunctionList&);

public:
    DLLLOCAL ModuleContextFunctionList() {
    }

    DLLLOCAL ~ModuleContextFunctionList() {
        assert(empty());
    }

    DLLLOCAL void clear();
};

class QoreModuleContext {
public:
    ModuleContextNamespaceList mcnl;
    ModuleContextFunctionList mcfl;

    DLLLOCAL QoreModuleContext(const char* n, qore_root_ns_private* n_rns, ExceptionSink& xs);

    DLLLOCAL ~QoreModuleContext() {
        assert(!err);
    }

    DLLLOCAL void error(const char* fmt, ...);

    DLLLOCAL bool hasError() const {
        return xsink;
    }

    //! Returns the sink of the module's initialization (qore#7680)
    DLLLOCAL ExceptionSink& getXSink() {
        return xsink;
    }

    DLLLOCAL void commit();

    DLLLOCAL void rollback() {
        mcnl.clear();
        mcfl.clear();
    }

    DLLLOCAL qore_root_ns_private* getRootNS() const {
        return rns;
    }

    DLLLOCAL const char* getName() const {
        return name;
    }

    //! Records that the module's namespace has been merged into the Program's (qore#9292)
    DLLLOCAL void setNamespaceMerged() {
        ns_merged = true;
    }

    //! Returns true if the module's namespace has been merged into the Program's
    DLLLOCAL bool isNamespaceMerged() const {
        return ns_merged;
    }

protected:
    const char* name;
    qore_root_ns_private* rns;
    QoreStringNode* err = nullptr;
    //! set by the namespace initialization of an AOT module
    bool ns_merged = false;
    QoreModuleContext* parent;
    ExceptionSink& xsink;
};

class QoreModuleDefContext {
public:
    typedef std::set<std::string> strset_t;
    typedef std::map<std::string, std::string> strmap_t;

    QoreValue init_c{}, // the initialization closure
        del_c{};         // the destructor closure

    const QoreProgramLocation* init_loc = nullptr,
        * del_loc = nullptr;

    //! child module specifications declared with %try-child-module, in declaration order
    /** @see design/qore-module-structure.md "Child Modules"
    */
    std::vector<std::string> child_vec;

    DLLLOCAL QoreModuleDefContext() {
    }

    DLLLOCAL virtual ~QoreModuleDefContext() {
        init_c.discard(nullptr);
        del_c.discard(nullptr);
    }

    // set of valid tags
    static strset_t& vset;

    // set of tag definitions
    strmap_t vmap;

    DLLLOCAL int set(const QoreProgramLocation* loc, const char* key, QoreValue val);

    //! sets the \c domains key: the functional domains that the module declares (see
    //! qore_program_private::setModuleOwnDomains())
    DLLLOCAL int setDomains(const QoreProgramLocation* loc, QoreValue val);

    //! applies the functional domains that the module declares (\c domains) to its Program; returns the inherited
    //! restrictions that were removed
    DLLLOCAL virtual int64 applyDomains(int64 dom);

    //! returns the Program of the module that this context defines, if known; the context applies only to the parse of
    //! that Program, not to another Program parsed while the module is loaded (ex: from its init closure)
    DLLLOCAL virtual const QoreProgram* getDefinitionProgram() const {
        return nullptr;
    }

    //! Records a child module declared with %try-child-module in this module
    /** @param loc the location of the directive
        @param spec the module specification (feature name with an optional version constraint)
        @param mod_name the name of the module being defined, if known

        @return 0 for OK, -1 if a parse error was raised
    */
    DLLLOCAL int addChild(const QoreProgramLocation* loc, const char* spec, const char* mod_name);

    DLLLOCAL const char* get(const char* str) const {
        strmap_t::const_iterator i = vmap.find(str);
        return i == vmap.end() || i->second.empty() ? nullptr : i->second.c_str();
    }

    DLLLOCAL int parseInit();

    DLLLOCAL bool hasInit() const {
        return init_c ? true : false;
    }

    DLLLOCAL int init(QoreProgram& pgm, ExceptionSink& xsink);

    DLLLOCAL AbstractQoreNode* takeDel();

protected:
    //! true while the keys of a module declaration that was rejected as a duplicate are parsed: they are ignored
    /** see QoreUserModuleDefContextHelper::setNameInit() (qore#7794)
    */
    bool ignore_keys = false;

    DLLLOCAL int initClosure(const QoreProgramLocation* loc, QoreValue& c, const char* n);
};

DLLLOCAL QoreValue do_op_background(const QoreValue left, ExceptionSink* xsink);
DLLLOCAL QoreValue do_op_background(RuntimeConfig& rc, const QoreValue left, ExceptionSink* xsink);

class QoreIRFunction;
struct QoreAOTContext;

//! The code that evaluates a background expression in the new thread; see do_op_background_helper()
struct QoreBackgroundHelperCode {
    //! the helper's IR, executed by the IR interpreter when there is no native code
    const QoreIRFunction* ir = nullptr;
    //! the helper's native code compiled by the JIT, if any
    uint64_t (*jit_fn)(ExceptionSink*) = nullptr;
    //! the helper's native code in a compiled module, if any; it runs with \a aot_ctx
    uint64_t (*aot_fn)(QoreAOTContext*, ExceptionSink*) = nullptr;
    //! the AOT context of the function that starts the thread, which the helper shares
    QoreAOTContext* aot_ctx = nullptr;
};

//! how the thread of a background helper uses the object of the code that starts it
/** The thread holds the object while it runs when the expression calls methods of the object.  The AST interpreter
    runs the thread with the object as its context, and so checks that the object has not been deleted when the thread
    starts, only when the expression is a call of a method of the object; a call elsewhere in the expression checks the
    object when it is made, so the expression runs until then (qore#5973).
*/
enum QoreBackgroundHelperSelf : uint8_t {
    //! the thread does not use the object
    QBHS_NONE = 0,
    //! the expression is a call of a method of the object: the thread checks the object when it starts
    QBHS_CHECKED = 1,
    //! the expression calls methods of the object elsewhere: each call checks the object
    QBHS_HELD = 2,
};

//! Starts a thread evaluating a background expression with its helper (QoreIRBackgroundInstruction)
/** The starting code has evaluated the values that the expression takes when the thread starts.  The new thread
    instantiates the helper's parameters with them, runs the helper and releases its value, as the AST interpreter's
    background thread does with the copy of the expression.

    @param code the helper to run
    @param params the helper's parameters
    @param values the value of each parameter, borrowed: the thread takes references of its own
    @param num the number of parameters and values
    @param self_mode how the thread uses the object of the starting code
    @param callee the index of the value that is the callee of a call of a closure or call reference that the
    expression is, or the object of a call of a method (which is checked as the AST interpreter checks the callee;
    qore#7087), QBH_CHECK_IN_THREAD if the expression has no such callee among the values (the new thread computes the
    code that it calls, which is checked when it is called: qore_check_background_direct_entry()), or
    QBH_CALLEE_UNKNOWN if the starting code does not say (every closure, call reference and object of the values is
    checked then, qore#7056)
    @param xsink for exceptions raised starting the thread

    @return the TID of the new thread, or NOTHING if an exception was raised
*/
DLLLOCAL QoreValue do_op_background_helper(const QoreBackgroundHelperCode& code, LocalVar* const* params,
        const QoreValue* values, size_t num, QoreBackgroundHelperSelf self_mode, int callee, ExceptionSink* xsink);

//! the callee of a background helper's expression is not known: every closure and call reference is checked
#define QBH_CALLEE_UNKNOWN -1
//! the expression of a background helper has no callee among its values: the code that it calls is checked in the
//! new thread (qore_check_background_direct_entry(), qore#7087)
#define QBH_CHECK_IN_THREAD -2

//! Runs a background helper in the thread started by do_op_background_helper(), with its parameters instantiated
/** Defined with the JIT runtime, which owns the native calling conventions.
*/
DLLLOCAL QoreValue qore_run_background_helper(const QoreBackgroundHelperCode& code, ExceptionSink* xsink);

class QoreIRBackgroundInstruction;

//! Starts a thread running the helper of a background expression with the IR interpreter
/** @param inst the instruction starting the thread
    @param values the value of each of the helper's parameters, borrowed
    @param xsink for exceptions raised starting the thread

    @return the TID of the new thread, or NOTHING if an exception was raised
*/
DLLLOCAL QoreValue qore_ir_start_background_helper(const QoreIRBackgroundInstruction& inst, const QoreValue* values,
        ExceptionSink* xsink);

//! Applies the background operator's closure capture rules to a value taken when the thread starts
/** Must be called with a BackgroundClosureCaptureHelper in scope; see copy_value_and_resolve_lvar_refs().

    @param v the value, referenced; released if an exception is raised
    @param xsink for the exception raised for an invalid capture

    @return the value, or NOTHING if an exception was raised

    @throw std::bad_alloc if the object of a closure cannot be recorded; the value is released then (qore#8324)
*/
DLLLOCAL QoreValue background_check_value_capture(QoreValue v, ExceptionSink* xsink);

// updates the active exception count
DLLLOCAL void inc_active_exceptions(int diff);

//! returns the number of exceptions active on the current thread (the count that backs q_active_exception())
/** q_active_exception() is true exactly when this count is greater than 0; used by active_exception_count()
*/
DLLLOCAL unsigned q_active_exception_count();

//! The bound of a loop that releases values which the code that the release runs can store again (qore#9751)
/** The destructors and the thread resource handlers run by a release are Qore code, which can store new values where
    the release has passed already: save thread-local data, set thread resources, mark them, enter a Program for the
    first time in the thread (which gives the thread new data there), start a transaction or acquire a pooled
    connection.  Each loop that releases such values therefore releases them in passes: a pass releases what was
    stored before it started, and the values stored meanwhile are released by the next pass.

    A pass is counted for the code of a Program that stores a value in it (its counted owner): for a Program that a
    sandbox governs, the governing sandbox, or for one that governed code created, the counted owner of that code (so
    that all Programs that a sandbox's code creates share one count), for any other Program the Program itself; code
    that governed code calls, or whose objects it releases, is counted for the innermost governed Program of the
    thread's calls (see qore_release_store_owner()).  An owner is bounded by its own passes: its regular stores (a
    saved value or a thread resource) are refused after \c OWNER_PASSES passes of the release, and its first entries
    into Programs after \c FIRST_ENTRY_PASSES passes of its own, counted apart (a first entry gives a Program's data
    once and releases it, so an owner that enters many Programs runs on past the per-owner cap of its regular stores).
    A first entry that a sandbox's code causes is counted for that sandbox, not for the entered Program, so a sandbox
    cannot spend another owner's passes.  An owner already counted -- a sandbox among them -- keeps these per-owner
    caps of its own and is never refused by the new-owner ceiling below, so that the legal teardown of a fixed set of
    owners (any number of sandboxes reused across their passes) takes passes from no other owner and is never cut
    short.

    Beyond the per-owner caps, all owners are bounded by \c RELEASE_PASS_CEILING passes counted over the passes that
    introduce a new owner (one not yet seen in the bound), governed or not: the host can make a fresh %Program in each
    pass -- unsandboxed, or with a fresh sandbox manager -- a new owner that the per-owner caps never reach, so this
    ceiling on the new-owner passes is the one bound that ends such a release.  A first entry into a %Program is
    counted for that %Program (for the sandbox that causes it, if any), and a chain of more than
    \c FIRST_ENTRY_PASSES first entries of one owner is refused with \c PROGRAM-ERROR.

    Release loops nest (a Program deleted by a destructor that a release runs, for example): a value is counted by
    every bound of the thread's stack of bounds, once in each pass of each of them, and refused if one of them refuses
    it, so that a loop whose passes store their values in nested loops ends as well.

    What is guaranteed: a release ends.  The stores of each owner are refused after at most \c OWNER_PASSES passes of
    its regular stores and \c FIRST_ENTRY_PASSES passes of its first entries; a new owner is refused, beyond that,
    once the passes that introduce a new owner (governed or not) reach \c RELEASE_PASS_CEILING, which bounds the
    length of a release in which a fresh owner appears in each pass (an owner already counted keeps its own per-owner
    caps and is never refused by the ceiling).  A cleanup that a %Program calls (one that is
    not a loop owner, such as a direct call of @ref Qore::throw_thread_resource_exceptions()
    "throw_thread_resource_exceptions()") is bounded per owner but not by the ceiling, as its code runs as long as the
    %Program's does.

    The loop owners are the end of a thread (ThreadData), the release of a pool worker's data between two tasks and the
    deletion of a Program; a loop that runs outside of them (ex: throw_thread_resource_exceptions()) has a bound of its
    own.  The values that exist are always released; only new ones are refused.

    Used by the thread that owns it only.  Allocates nothing until a value is stored during a release.
*/
class QoreReleaseBound {
public:
    //! the loop owner
    enum Kind : unsigned char {
        //! a release loop outside of the loop owners below
        RB_LOOP,
        //! the end of a thread
        RB_THREAD_END,
        //! the release of a pool worker's data between two tasks: refused thread-local data is dropped silently
        RB_TASK_CLEAR,
        //! the deletion of a Program
        RB_PROGRAM_DELETION,
    };

    //! the passes in which the code of one owner can store values
    /** High enough for a chain of resources, each of which sets the next one, that ends by itself (qore#9789)
    */
    static constexpr unsigned OWNER_PASSES = 100;
    //! the passes in which the code of one owner can make first entries into Programs: higher than the per-owner cap
    //! on regular stores, as a first entry gives a Program's data once and releases it, so an owner that enters many
    //! Programs runs on past OWNER_PASSES, bounded by this cap of its own passes (qore#9751)
    static constexpr unsigned FIRST_ENTRY_PASSES = 256;
    //! a ceiling on the number of passes that introduce a new owner (one not yet seen in this bound), governed or
    //! not, in the release of a loop owner: the host can make a fresh Program -- unsandboxed, or with a fresh sandbox
    //! manager -- in each pass, a new owner that the per-owner caps never reach, so this ceiling on the new-owner
    //! passes is the one bound that ends such a release.  An owner already counted keeps its own per-owner caps and is
    //! never refused by the ceiling, so the legal teardown of a fixed set of owners (any number of sandboxes reused
    //! across their passes) cannot be cut short.  It does not apply to a cleanup that a Program calls (not a loop
    //! owner), which is bounded only per owner (qore#9751, qore#9789)
    static constexpr unsigned RELEASE_PASS_CEILING = 1024;

    DLLLOCAL explicit QoreReleaseBound(Kind kind = RB_LOOP) : kind(kind) {
    }

    DLLLOCAL QoreReleaseBound(const QoreReleaseBound&) = delete;
    DLLLOCAL QoreReleaseBound& operator=(const QoreReleaseBound&) = delete;

    //! Starts a new pass: the loop releases the values that were stored during its last pass
    DLLLOCAL void nextPass() {
        ++pass;
    }

    //! Records a value that the code of \a pgm stores in this bound and in every bound below it on the thread's stack
    //! of bounds; returns the limit (a number of passes) by which one of them refuses the value, or 0
    /** @param pgm the Program of the code that stores the value, or nullptr for code of no Program
        @param first_entry true for the first entry of the thread into \a pgm: an entry into a Program that no
        sandbox governs is never refused because of the count of a governed owner, and it is counted for that owner
        only while the owner has not reached the limit

        Never throws: a count that cannot be recorded (std::bad_alloc) refuses the value
    */
    DLLLOCAL unsigned storeRefused(const QoreProgram* pgm, bool first_entry = false) noexcept;

    //! Returns true if the code of an owner has used up its passes, or that of the governed owners together theirs,
    //! since the last call of takeLimitReached(): its values are refused from the next pass on
    DLLLOCAL bool limitReached() const {
        return limit_reached;
    }

    //! Returns limitReached() and resets it; each limit is reported once
    DLLLOCAL bool takeLimitReached() {
        const bool rv = limit_reached;
        limit_reached = false;
        return rv;
    }


private:
    friend class QoreReleaseBoundScope;

    //! an owner of release-counted stores (qore#9751): a single Program or sandbox (host 0), or the pair of a
    //! sandbox S that governs a host Program's store and the host Program H whose code makes it (decision 1360
    //! point 3).  A real composite of the two keys, compared field by field, so two distinct pairs are never the
    //! same key (the hash below may collide; operator== decides identity)
    struct OwnerKey {
        uint64_t owner = 0;
        uint64_t host = 0;
        bool operator==(const OwnerKey& o) const { return owner == o.owner && host == o.host; }
    };
    //! hashes an OwnerKey; a hash collision is harmless (operator== decides identity)
    struct OwnerKeyHash {
        size_t operator()(const OwnerKey& k) const noexcept {
            size_t h = std::hash<uint64_t>()(k.owner);
            return h ^ (std::hash<uint64_t>()(k.host) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2));
        }
    };

    //! an owner's passes
    struct OwnerCount {
        //! the last pass in which the owner made a regular store (a saved value or a thread resource)
        uint64_t last_pass = 0;
        //! the passes in which it made regular stores
        unsigned passes = 0;
        //! the last pass in which the owner made a first entry into a Program
        uint64_t fe_last_pass = 0;
        //! the passes in which it made first entries into Programs: counted apart from regular stores, with the
        //! higher first-entry cap, so that an owner's first entries and its regular stores are each bounded on their
        //! own (qore#9751)
        unsigned fe_passes = 0;
    };

    //! Returns the limit by which this bound refuses a value of the owner \a key in its current pass, or 0
    /** An owner already counted keeps its own per-owner caps (OWNER_PASSES for regular stores, FIRST_ENTRY_PASSES for
        first entries) and is never refused by the new-owner ceiling; a pass that introduces an owner not yet seen in
        this bound, governed or not, is bounded by RELEASE_PASS_CEILING passes of its own kind (see count()).

        @param first_entry true for the first entry of the thread into a Program: bounded by the owner's own
        first-entry cap, apart from its regular stores (its Program's data is given once and released)
    */
    DLLLOCAL unsigned refuses(const OwnerKey& key, bool first_entry) const;

    //! Counts a value of the owner \a key in the current pass; may throw std::bad_alloc
    /** A pass in which an owner not yet seen in this bound first appears advances the new-owner ceiling, governed or
        not (see new_owner_passes).

        @param first_entry true for a first entry of the thread into a Program (counted apart, with the first-entry
        cap), false for a regular store
    */
    DLLLOCAL void count(const OwnerKey& key, bool first_entry);

    //! the counts, by owner key: an OwnerKey is a single owner {k, 0}, or the {sandbox, host} pair of a
    //! governed host store (decision 1360 point 3); the IDs it is made of are never used again (see
    //! storeRefused())
    std::unordered_map<OwnerKey, OwnerCount, OwnerKeyHash> counts;
    //! the current pass
    uint64_t pass = 1;
    //! the passes that introduced an owner not yet seen in this bound, governed or not, counted once per pass however
    //! many new owners first appeared in it (a loop owner only): the ceiling on it ends a release in which a fresh
    //! owner appears in each pass.  An owner already counted does not advance it, so no number of reused sandboxes
    //! brings the ceiling closer (qore#9751)
    unsigned new_owner_passes = 0;
    //! the last pass counted in new_owner_passes (its own "counted in this pass already" mark)
    uint64_t last_new_owner_pass = 0;
    //! true if an owner has used up its passes since the last call of takeLimitReached()
    bool limit_reached = false;
    //! the loop owner
    Kind kind;
    //! the bound that was the thread's current one before this one (see QoreReleaseBoundScope)
    QoreReleaseBound* prev = nullptr;
};

//! Makes a bound the calling thread's current one while a release loop runs (qore#9751)
/** The values stored while a thread has a current bound are counted by it (see QoreReleaseBound::storeRefused()).
*/
class QoreReleaseBoundScope {
public:
    //! Makes \a bound the thread's current bound, the bound of a loop owner; nothing if \a bound is nullptr
    DLLLOCAL explicit QoreReleaseBoundScope(QoreReleaseBound* bound);

    //! For a release loop: uses the thread's current bound, or a bound of its own if the thread has none
    DLLLOCAL QoreReleaseBoundScope();

    DLLLOCAL ~QoreReleaseBoundScope();

    DLLLOCAL QoreReleaseBoundScope(const QoreReleaseBoundScope&) = delete;
    DLLLOCAL QoreReleaseBoundScope& operator=(const QoreReleaseBoundScope&) = delete;

    //! Starts a new pass of the bound (see QoreReleaseBound::nextPass())
    DLLLOCAL void nextPass() {
        if (bound) {
            bound->nextPass();
        }
    }

private:
    //! the bound of a loop that runs while the thread has none
    QoreReleaseBound own;
    //! the bound used, or nullptr (the thread has no data)
    QoreReleaseBound* bound = nullptr;
    //! the thread's data, if the scope made a bound its current one
    ThreadData* td = nullptr;

    DLLLOCAL void push(ThreadData* td, QoreReleaseBound* b);
};

//! One budget of the limits of the sandboxes of a Program for the governed code that its deletion runs (qore#9751)
/** The budgets of the sandboxes of the deleted Program (its own and its creator's, for each limit that applies to a
    call into the Program) are started when the release of its values starts, and are attached to the thread whenever
    the deletion enters code that one of these sandboxes governs (see attachFor()), in place of a budget of its own for
    each entry: all of the governed code that the deletion runs shares them, so that a deletion that runs many
    destructors, each of them within the limits, ends in time as well.  The code of other Programs that the deletion
    runs is not under them: the destructor of an object of the deleting code that the Program held runs to its end,
    that of an object of a host class that governed code created has the budget of the object's provenance, as
    outside of a deletion; the governed code that it calls is under them.  Once a budget is used up, the destructors of
    the governed classes are skipped (see qore_class_private::deletionTimeOver()), so that the deletion reports it once.

    The wall time counts from the start of the release, the CPU time only while governed code runs.  A budget that
    cannot be recorded makes each governed entry of the deletion a call whose limits cannot be enforced (it raises
    \c SANDBOX-ERROR, as such a call does); if the list of the budgets cannot be allocated, each governed entry has
    budgets of its own, as when no deletion runs.  Never throws.

    A deletion that governed code runs, inside a budget of the same sandbox, is a part of that call: it starts nothing;
    and a deletion that runs within the deletion of a Program of the same sandbox (from the destructor of an object of
    other code) shares the outer deletion's budget.
*/
class QoreProgramDeletionBudgetScope {
public:
    //! Default-constructed inactive scope; activate with activateObjectRelease() for a governed object release
    DLLLOCAL QoreProgramDeletionBudgetScope() noexcept = default;

    //! Starts the budgets; nothing if \a pp is nullptr or no sandbox governs the Program
    DLLLOCAL explicit QoreProgramDeletionBudgetScope(qore_program_private* pp) noexcept;

    DLLLOCAL ~QoreProgramDeletionBudgetScope() {
        if (td) {
            reset();
        }
    }

    //! Activates a lazy per-owner budget scope for a governed object release on \a t (qore#9788)
    DLLLOCAL void activateObjectRelease(ThreadData* t) noexcept;

    //! Ends the scope if active and releases its budgets
    DLLLOCAL void reset() noexcept;

    //! Returns true if this scope is active on the current thread
    DLLLOCAL bool isActive() const noexcept {
        return td != nullptr;
    }

    DLLLOCAL QoreProgramDeletionBudgetScope(const QoreProgramDeletionBudgetScope&) = delete;
    DLLLOCAL QoreProgramDeletionBudgetScope& operator=(const QoreProgramDeletionBudgetScope&) = delete;

    //! Returns the budgets list of this scope (qore#9788)
    DLLLOCAL const QoreSandboxBudgetList& getBudgets() const noexcept {
        return budgets;
    }

    //! Returns the next outer scope on the thread (qore#9788)
    DLLLOCAL const QoreProgramDeletionBudgetScope* getPrev() const noexcept {
        return prev;
    }

    //! Attaches the budgets that the deletions of the thread have for the sandboxes of the entered code
    /** Called when the thread enters a Program that \a own or \a creator governs, before the budgets of the entry are
        started, which then exist already for these sandboxes, and when a deletion starts, before its own budgets are
        started (a deletion that a host destructor runs within the deletion of a Program of the same sandbox shares the
        outer deletion's budget).  One budget of each sandbox is attached, the innermost deletion's; a budget that the
        thread has already is not attached again

        @param td the calling thread's data
        @param own the sandbox of the entered Program, or nullptr
        @param creator the sandbox of the code that created it, or nullptr
        @param owner the helper that leaves the entry (QoreSandboxBudgetStack::leave())
        @param include_object_release if false, attach only budgets of Program deletions (not object-release scopes),
        so ordinary calls from host destructors held inside a governed object keep independent budgets (qore#9788)
    */
    DLLLOCAL static void attachFor(ThreadData* td, const QoreSandboxManager* own, const QoreSandboxManager* creator,
            const void* owner, bool include_object_release = true);

    //! Returns 1 if \a pgm is the Program of a deletion that the thread runs and a budget of that deletion has
    //! expired, 0 if it is one and none has, -1 if it is none of them
    /** Compares the pointer only, so that a Program to which no reference can be taken any more (it is being
        deleted) can be given
    */
    DLLLOCAL static int deletedProgramExpired(ThreadData* td, const QoreProgram* pgm,
            ExceptionSink* xsink = nullptr);

    //! Checks post-expiry construction for a Program being deleted by this thread (to which no reference can be taken)
    /** Returns 1 if refused (SANDBOX-TIMEOUT raised in \a xsink), 0 if matched and allowed, or -1 if \a pgm is not
        being deleted by this thread (qore#9788).
    */
    DLLLOCAL static int checkPostExpiryForDeletedProgram(ThreadData* td, const QoreProgram* pgm,
            ExceptionSink* xsink, const char* operation);

    //! Returns the scope of the deletion of \a pgm if the thread runs it, or nullptr; compares the pointer only
    DLLLOCAL static const QoreProgramDeletionBudgetScope* findDeletion(const ThreadData* td, const QoreProgram* pgm);

    //! Returns the sandbox of the Program that is deleted, or nullptr
    DLLLOCAL const QoreSandboxManager* getOwn() const noexcept {
        return own;
    }

    //! Returns the sandbox of the code that created the Program that is deleted, or nullptr
    DLLLOCAL const QoreSandboxManager* getCreator() const noexcept {
        return creator;
    }

    //! Returns true if a budget that a deletion that the thread runs has for \a own or \a creator has expired or is
    //! used up (see governedEnd()); if \a xsink is non-null and the expired budget has not been reported yet, reports
    //! it once via SANDBOX-TIMEOUT (qore#9788)
    DLLLOCAL static bool expiredFor(ThreadData* td, const QoreSandboxManager* own, const QoreSandboxManager* creator,
            ExceptionSink* xsink = nullptr);

    //! Called when governed code that \a owner attached the budgets of the deletions for ends
    /** A deletion's budget that \a owner attached counts as used up if another budget of the same sandbox on the
        thread's frames has expired: the code ended under it (the budget of the host part of an object whose release
        runs the code, or of a host destructor that calls it), and no later code of the sandbox in the deletion may run,
        so that the deletion reports the end of its time once.  The mark is the budget's, not the deletion's: the
        deletion's budgets of other sandboxes are not used up, and a deletion that shares the budget sees it, also one
        that starts later.  The code of host classes does not call it, and code of the sandbox that did not run, or
        started when the other budget had expired already, marks nothing: the host part's own use of its budget uses up
        nothing
    */
    DLLLOCAL static void governedEnd(ThreadData* td, const void* owner);

    //! Records budgets newly entered under \a owner in the innermost active deletion/release scope so later
    //! destructors of the same sandbox owner in the same release share them (qore#9788)
    DLLLOCAL static void recordForDynamic(ThreadData* td, const void* owner) noexcept;

private:
    //! the thread's data if the scope is the thread's innermost deletion
    ThreadData* td = nullptr;
    //! the deleted Program, for its identity only (see deletedProgramExpired())
    const QoreProgram* pgm = nullptr;
    //! the deletion below this one on the thread
    QoreProgramDeletionBudgetScope* prev = nullptr;
    //! the sandboxes of the deleted Program (referenced), or nullptr
    QoreSandboxManager* own = nullptr;
    QoreSandboxManager* creator = nullptr;
    //! the budgets (referenced)
    QoreSandboxBudgetList budgets;
};

//! Minimal 1-pointer guard for a governed object release scope (qore#9788)
/** Keeps doDeleteIntern() and RObject::deleteOrDefer() to a single null pointer on the stack with no out-of-line
    call or vector construction on the non-governed fast path.
*/
class QoreObjectReleaseBudgetGuard {
public:
    DLLLOCAL QoreObjectReleaseBudgetGuard() noexcept = default;

    DLLLOCAL ~QoreObjectReleaseBudgetGuard() {
        if (scope) {
            destroy();
        }
    }

    //! Activates a per-owner release scope for a governed object if no deletion/release scope or active call of
    //! \a obj_own / \a obj_creator is already running on the thread
    DLLLOCAL QORE_INTERN_NOINLINE void activate(const QoreSandboxManager* obj_own,
            const QoreSandboxManager* obj_creator) noexcept;

    //! Ends the scope if active
    DLLLOCAL void reset() noexcept {
        if (scope) {
            destroy();
        }
    }

    //! Returns true if this guard owns an active release scope
    DLLLOCAL bool isActive() const noexcept {
        return scope != nullptr;
    }

    DLLLOCAL QoreObjectReleaseBudgetGuard(const QoreObjectReleaseBudgetGuard&) = delete;
    DLLLOCAL QoreObjectReleaseBudgetGuard& operator=(const QoreObjectReleaseBudgetGuard&) = delete;

private:
    DLLLOCAL QORE_INTERN_NOINLINE void destroy() noexcept;

    QoreProgramDeletionBudgetScope* scope = nullptr;
};

//! Fast-path check: returns true if any sandbox budget on the current thread (frames or deletion scopes) is over
//! (expired or used up), so callers can skip class-hierarchy walks and cleanup lookups on the normal path (qore#9788)
DLLLOCAL bool qore_sandbox_has_over_on_thread();

//! Checks whether post-expiry object creation/copy/deserialization for \a own / \a creator is refused (qore#9788)
DLLLOCAL bool qore_sandbox_check_post_expiry_for_manager(const QoreSandboxManager* own,
        const QoreSandboxManager* creator, ExceptionSink* xsink, const char* operation);
DLLLOCAL bool qore_sandbox_check_post_expiry_any(ExceptionSink* xsink, const char* operation);

//! Checks post-expiry construction for a Program being deleted by this thread (to which no reference can be taken)
/** Returns 1 if refused (SANDBOX-TIMEOUT raised in \a xsink), 0 if matched and allowed, or -1 if \a pgm is not
    being deleted by this thread (qore#9788).
*/
DLLLOCAL int qore_sandbox_check_post_expiry_for_deleted_program(const QoreProgram* pgm, ExceptionSink* xsink,
        const char* operation);

//! Checks whether post-expiry thread creation is refused for any expired sandbox on the current thread (qore#9788)
DLLLOCAL bool qore_sandbox_check_post_expiry_thread(ExceptionSink* xsink);

//! Returns true if the closure or call reference runs the code of a sandboxed Program, or if such code made it
/** A call reference to a function or a method, also a builtin one, counts by the Program that created it if that
    Program is sandboxed (a call enters it), and a bound callback or a capability also by the code that it holds.  A
    closure counts only by the Program of its code: no creator is asked for it, as it is not a
    ResolvedCallReferenceNodeIntern.  qore_call_reference_runs_sandboxed_code() answers a related question, and can
    answer it differently.

    @return false for any other value
*/
DLLLOCAL bool qore_callable_is_sandboxed(const QoreValue v);

//! Suppresses duplicate SANDBOX-TIMEOUT in destructor sink \a de when its budget was already reported (qore#9788)
DLLLOCAL void qore_sandbox_suppress_duplicate_timeout(ExceptionSink* de, ExceptionSink* xsink);

//! The budgets of the destructors of one object with sandbox provenance (qore#9751)
/** An object's destructors run under two budgets at most, which take turns on the thread under the owner of the
    object's provenance helper (QoreSandboxProvenanceHelper):
    - the budget of the sandbox part, for the destructors of the classes that a sandbox governs: the budgets that the
      provenance started, or in a deletion of a Program of the object's sandbox the deletion's budgets, which replace
      them, so that the end of the time by the sandbox's code is one end for the object and the deletion;
    - the budget of the host part, for the destructors of all other classes of the hierarchy (host and builtin
      classes, with the release of the private data of a builtin class without a destructor of its own): started when
      the first host part begins, and attached again for each later one, so that all host parts of the object share
      one extra limit.

    When the hierarchy changes from one kind of part to the other, the budgets of the part that ends are left and those
    of the part that begins are attached, with what is left of them: the CPU time of a budget counts only while it is
    attached; its wall time runs on.  Nothing is done for an object without provenance, for a helper whose context was
    already in effect (the destructors then share the budget of the outer call, as any code there), and in a trusted
    build, where each entry has budgets of its own.  The budgets that are attached at the end are left by the
    provenance helper.  Never throws: a list that cannot be allocated leaves the budgets as they are (the host parts
    then share the budget of the sandbox part).

    An object without provenance, or whose context was in effect already, has no budgets of its own.  If a time limit of
    the outer call has ended, the destructor of each class of its hierarchy whose code a sandbox governs has that
    sandbox's second budget for its cleanup all the same (qore#9788), as those of any other object.
*/
class QoreObjectDestructorBudgets {
public:
    //! Takes the budgets of the sandbox part; \a provenance must have applied the object's context just before
    DLLLOCAL explicit QoreObjectDestructorBudgets(const QoreSandboxProvenanceHelper& provenance);

    //! Releases the references of the lists (the frames on the thread are left by the provenance helper)
    DLLLOCAL ~QoreObjectDestructorBudgets();

    //! Called before the destructor (or the release of the private data) of each class of the hierarchy
    DLLLOCAL void enterPart(const qore_class_private& cls) {
        if (active) {
            enterPartIntern(cls);
        } else if (in_call) {
            attachCleanupInCall(cls);
        }
    }

    //! Called when the destructor of the class entered last runs: it was not skipped
    DLLLOCAL void destructorRuns() {
        if (active && !in_host) {
            sandbox_ran = true;
        }
    }

    DLLLOCAL QoreObjectDestructorBudgets(const QoreObjectDestructorBudgets&) = delete;
    DLLLOCAL QoreObjectDestructorBudgets& operator=(const QoreObjectDestructorBudgets&) = delete;

private:
    ThreadData* td = nullptr;
    const QoreSandboxProvenanceHelper* helper = nullptr;
    //! the budgets of the sandbox part and of the host part (referenced)
    QoreSandboxBudgetList sandbox_part, host_part;
    //! true if the budgets take turns
    bool active = false;
    //! true while the host part's budgets are attached
    bool in_host = false;
    //! true once the host part's budgets were started
    bool host_started = false;
    //! true once a destructor ran in the current sandbox part (see QoreProgramDeletionBudgetScope::governedEnd())
    bool sandbox_ran = false;
    //! true if the object has no budgets of its own (no provenance, or its context was in effect already)
    bool in_call = false;
    //! true if the second budget for the cleanup can be attached with this object as the owner
    bool cleanup_attached = false;

    DLLLOCAL void enterPartIntern(const qore_class_private& cls);

    //! Attaches the second budget for the cleanup of the sandboxes of the given class, for its part only
    DLLLOCAL void attachCleanupInCall(const qore_class_private& cls);
};

// purges the resources set since the last mark, also those that their cleanup sets, then removes the mark; returns 0
// if the last mark has been cleared, -1 if there are more marks to check
DLLLOCAL int purge_thread_resources_to_mark(ExceptionSink* xsink);
DLLLOCAL void purge_thread_resources(ExceptionSink* xsink);

//! Releases the scoped values and the resources of the main thread in the library cleanup
/** At its start, after the del functions of the modules, after the data of each module is cleared and after the targets
    of their opaque references are cleared: before the modules are deleted, as the destructors of the values need the
    Programs of the modules (see QoreScopedThreadValue.h).  Both are released until neither is left, in passes of the
    thread's current bound.
*/
DLLLOCAL void qore_release_main_thread_values(ExceptionSink* xsink);
//! Cleans up the resources of the calling thread, which is ending, and those that their cleanup sets
/** When the code of a Program has used up the passes in which it can store values (see QoreReleaseBound), this returns
    with resources left: the caller must release the thread's data and then the rest of the resources, as
    end_thread_data() does (qore#9699, qore#9789)
*/
DLLLOCAL void end_thread_resources(ExceptionSink* xsink);
DLLLOCAL void purge_pgm_thread_resources(const QoreProgram* pgm, ExceptionSink* xsink);
DLLLOCAL void mark_thread_resources();
DLLLOCAL void beginParsing(const char* file, void* ps = NULL, const char* src = nullptr, int offset = 0);
//! Ends parsing the current source and returns the parse state of the source that included it
/** @param report_open_blocks if false, conditional and %try-module blocks left open are discarded without errors, as
    when the parse is stopped before the end of the source
*/
DLLLOCAL void* endParsing(bool report_open_blocks = true);
//! returns true if the file being parsed was included by another, whose scan resumes when it ends
DLLLOCAL bool parse_has_parent_buffer();
DLLLOCAL Context* get_context_stack();
DLLLOCAL void update_context_stack(Context* cstack);

DLLLOCAL const QoreStackLocation* get_runtime_stack_location();
//! returns the module Program whose code runs with the restrictions of a sandboxed caller on this thread, if any
DLLLOCAL const QoreProgram* runtime_get_module_call_program();

//! returns true if the thread's call Program context is \a pgm or none, and no call made on behalf of another Program
//! is pending (QoreCallbackCallerHelper)
/** A call of a reference whose explicit Program is \a pgm, the thread's current Program, sets that Program as the call
    Program context of the call (ProgramCallContextHelper in QoreFunction::evalFunction()), and the first user call of a
    callback that the runtime makes for another Program takes that Program's options as its caller's
    (runtime_take_call_caller_parse_options()); a call path that does neither may only be taken when both would change
    nothing (qore#5578)
*/
DLLLOCAL bool runtime_call_context_is_plain(const QoreProgram* pgm);
//! runtime_call_context_is_plain() with the current thread's data (qore_get_thread_data())
DLLLOCAL bool runtime_call_context_is_plain(const ThreadData* td, const QoreProgram* pgm);

//! returns the Program running on the thread (getProgram()), with the current thread's data (qore_get_thread_data())
DLLLOCAL QoreProgram* runtime_get_program(const ThreadData* td);

//! runtime_get_module_call_program() with the current thread's data (qore_get_thread_data())
DLLLOCAL const QoreProgram* runtime_get_module_call_program(const ThreadData* td);
//! returns the restrictions that the code of the module of runtime_get_module_call_program() has only because the
//! sandboxed caller that it runs for has them (QoreRuntimePoState::caller_restrictions), or none
DLLLOCAL QoreParseOptions runtime_get_module_call_caller_restrictions(const ThreadData* td);

//! Returns the number of cancellations and interrupts that cancellation points have raised in the current thread
/** A caller that runs code on behalf of the thread compares the number before and after the code to know whether the
    code raised a cancellation, which it may have handled (see QoreDebugProgramWithQoreObject)
*/
DLLLOCAL unsigned qore_get_cancel_raise_count();

#ifdef DEBUG
//! Debug-only: bumps the current thread's cancel raise count, so a test can reproduce a cancellation point
//! having raised a non-pending condition (ex: a sandbox memory limit no longer exceeded) without one firing
DLLLOCAL void qore_dbg_bump_cancel_raise_count();
#endif

//! Returns the number of the checks of qore_check_cancel() in the current thread that found a request pending
/** Counted with or without an exception sink: code whose cancellation checks only stop it (an IR lowering, which
    checks without an exception sink) compares the number before and after it to know whether a check stopped it; see
    qore_cancel_stopped()
*/
DLLLOCAL unsigned qore_get_cancel_found_count();

//! Returns true if code that failed was stopped by a request pending for the current thread (qore#8321)
/** The code was stopped if one of its cancellation checks found a request (qore_get_cancel_found_count() is no longer
    @p found_count) or if a request is pending now: a Program interrupt, an expired sandbox call budget, a sandbox
    memory limit, a thread or scope cancellation.  A request that is still pending is raised in @p xsink, if given.

    @param found_count qore_get_cancel_found_count() when the code started
    @param xsink where a request that is still pending is raised; may be null
    @param operation the operation named in the exception
*/
DLLLOCAL bool qore_cancel_stopped(unsigned found_count, ExceptionSink* xsink, const char* operation);

//! Lets the lowering and the optimization of the IR of a small function run to their end (qore#9787)
/** The work of the lowering is counted while it is made: the instructions, and the checks that the hold answers.  The
    work of the passes is given to startPasses(), in the units of qore_ir_get_pass_work(), and takes the place of the
    work of the lowering if it is more.  A hold ends when its work is over MaxWork.  The work of consecutive holds is
    added up.

    A hold can be made while another one is in effect: the work of both is added up.  A hold with \a start = false ends
    the caller's hold for its own lifetime: for a call that a pass evaluates, whose time the work does not tell.  An
    exception of such a call is not seen by the code that runs in the thread.  The object is used only by the thread
    that makes it.
*/
class QorePendingRequestHold {
public:
    //! the largest work of a hold, and of consecutive holds, in the units of qore_ir_get_pass_work()
    static constexpr size_t MaxWork = 500;

    //! Starts the hold for the lowering of a function, or ends the caller's hold
    DLLLOCAL explicit QorePendingRequestHold(bool start = false);

    //! Restores the state of the caller
    DLLLOCAL ~QorePendingRequestHold();

    //! The lowering was made to its end: \a work is that of the passes that follow
    DLLLOCAL void startPasses(size_t work);

    //! Counts an instruction that the lowering creates, if a hold is in effect in the current thread
    DLLLOCAL static void addInstruction();

    //! Adds work of a pass that startPasses() was not given, if a hold is in effect in the current thread
    DLLLOCAL static void add(size_t work);

    //! Called by a check that the hold answers; returns false if the hold has ended
    DLLLOCAL bool answersCheck();

    QorePendingRequestHold(const QorePendingRequestHold&) = delete;
    QorePendingRequestHold& operator=(const QorePendingRequestHold&) = delete;

private:
    ThreadData* td;
    // the hold of the caller
    QorePendingRequestHold* previous = nullptr;
    // the work that this hold added
    size_t counted = 0;
    // the number of requests raised in the thread when a hold that ends the caller's was made
    unsigned raise_count = 0;
    // false for a hold that ends the caller's
    const bool start;
    // true until startPasses()
    bool lowering;

    // adds work; the hold ends if there is too much
    DLLLOCAL void addWork(size_t work);
};

//! Checks for an explicit thread cancellation during parsing, respecting scope and cancellation deferral.
DLLLOCAL bool qore_check_thread_cancel(ExceptionSink& xsink, const char* operation);

//! Returns true if the current thread is cancelled or interrupted, as qore_check_cancel() decides, leaving out the
//! sandbox call budgets and memory limits of its callers; raises nothing (qore#7882)
/** For library work that the limits of governed code that called host code must not stop, such as the walk that
    marks a registered graph for host code before it is stored (QoreRegisteredGraphMarker): its work is bounded by the
    graph that it marks, and a cancellation or an interrupt of the thread still stops it.
*/
DLLLOCAL bool qore_check_cancel_no_limits(const char* operation);

//! Checks the sandbox limits and the interrupt of the Program between the elements of an operator (qore#10192)
/** For the loops of map, select, foldl and foldr and the comparisons of a sort, which are no cancellation points for a
    cancelled thread or a cancellation scope: cleanup code can use them on a cancelled thread.  Sandboxed code must not
    run past the limits of its call in them, so an expired time budget, an exceeded memory limit and the interrupt of
    the Program are raised here, but only if the code that runs is the sandbox's own; nothing is raised under a
    cancellation deferral.  See design/cooperative-cancellation.md

    @param xsink the exception that qore_check_cancel() raises for the same request is raised here
    @param operation the label of the operator in the exception

    @return true if an exception was raised
*/
DLLLOCAL bool qore_check_element_limits(ExceptionSink* xsink, const char* operation);

//! Checks the sandbox limits and the interrupt of the Program in a long operation on one value
/** As qore_check_element_limits(), but host code and the code of trusted modules stop here as well, after they have
    done a number of parts past the limit: their cleanup can still look at its values.  q_check_stack() makes the same
    check for one container in 16.

    @param xsink the exception that qore_check_cancel() raises for the same request is raised here
    @param operation the label of the operation in the exception
    @param parts the work done since the last check, in containers, characters or steps

    @return true if an exception was raised
*/
DLLLOCAL bool qore_check_walk_limits(ExceptionSink* xsink, const char* operation, size_t parts);

// documented below
DLLLOCAL extern std::atomic<int> qore_sandbox_interrupt_count;

//! The check of qore_check_walk_limits() for an operation that makes it for many containers
/** The first check is the whole one, and it finds the word with the requests of the thread.  While that word and the
    number of interrupts are 0, no limit and no interrupt is pending, and a later check is two loads; with any other
    value it is the whole one again (see QoreCancelPollWords for the same test in native code).  The two loads leave
    the count of the parts that host code has done past a limit as it is; the whole check sets it back.

    An object is used by one thread only, as a local variable of the operation: the word is the thread's own while the
    thread runs.
*/
class QoreWalkLimits {
public:
    //! Returns true if the whole check has to be made
    DLLLOCAL bool pending() const {
        return !bits || bits->load(std::memory_order_seq_cst)
            || qore_sandbox_interrupt_count.load(std::memory_order_seq_cst);
    }

    //! Makes the whole check, as qore_check_walk_limits() does
    DLLLOCAL bool check(ExceptionSink* xsink, const char* operation, size_t parts);

private:
    //! the requests of the thread (QoreThreadList::getCancelWord()); not known before the first check
    const std::atomic<unsigned>* bits = nullptr;
};

//! Checks for a cancellation of the thread in a long operation on one value that is no cancellation point
/** For an operation that code which cleans up on a cancelled thread uses as well, such as a regular expression match:
    the work is counted from the first check that finds a request (cancel_thread() or that of a cancellation scope),
    and THREAD-CANCELLED is raised only after QORE_WORK_PAST_CANCEL parts, so an operation of an ordinary size
    completes on a cancelled thread.  It does not check the limits and the interrupt of a sandbox: that is what
    qore_check_walk_limits() does.

    @param xsink the THREAD-CANCELLED exception is raised here
    @param operation the label of the operation in the exception
    @param parts the work done since the last check, in the unit of qore_check_walk_limits()
    @param work the work done since the request was found: 0 at the start of the operation

    @return true if an exception was raised
*/
DLLLOCAL bool qore_check_work_cancel(ExceptionSink& xsink, const char* operation, size_t parts, size_t& work);

//! Called when the thread has left its last sandbox call: host code that a later call runs has all its parts again
DLLLOCAL void qore_reset_walk_past_limit();

//! Counts the work of a loop with many small steps, and makes the check of qore_check_walk_limits() for much of it
/** A check at each step costs more than a small step, such as the replacement of one character.
*/
class QoreWalkWork {
public:
    //! Counts a step and makes the check if it is due
    /** @param bytes the bytes that the step has read and written; a step without any counts as well
        @param xsink an exception is raised here if a limit is reached
        @param operation the name of the operation for the exception

        @return true if an exception was raised
    */
    DLLLOCAL bool add(size_t bytes, ExceptionSink* xsink, const char* operation) {
        work += bytes + StepBytes;
        if (work < CheckBytes) {
            return false;
        }
        work = 0;
        return qore_check_walk_limits(xsink, operation, CheckBytes / StepBytes);
    }

private:
    //! what a step costs in addition to its bytes
    static constexpr size_t StepBytes = 16;
    //! the work between two checks
    static constexpr size_t CheckBytes = 65536;

    size_t work = 0;
};

//! Returns true if a sandbox governs the call that the thread runs, so that a limit or an interrupt can end it
DLLLOCAL bool qore_sandbox_governs_call();

//! Requests the cancellation of the current thread, scoped to a Program, as a cancellation of another thread
/** Program::cancelThread() refuses the current thread; a debugger callback that ends the thread while it raises
    another exception (the one that the callback was made for) makes the end of the thread stick with it: the next
    cancellation point of the thread raises it, also when the program catches the other exception (qore#5987)

    @param reason the reason of the cancellation, which ends the description of the exception that it raises
    @param scope_pgm_id the Program whose code the request applies to (see QoreThreadList::cancelThread())
*/
DLLLOCAL void qore_request_current_thread_cancel(const char* reason, qore_program_id_t scope_pgm_id);

//! Returns the location of the call stack frame of code being called, and clears the call site
/** The location of a frame is the location of the call expression that called the code, set by the call site with
    QoreRcCallSiteHelper (or the equivalent stores of IR and native code); without one, it is the thread's current
    runtime location.  The call site is cleared, as it is the location of this frame only, not of the frames of the
    calls that the called code makes.
*/
DLLLOCAL const QoreProgramLocation* take_runtime_call_location();
//! as take_runtime_call_location(), with the current thread's data (get_thread_data_for_native_calls()), for code
//! that makes several of these calls (qore#7336); the same applies to the other functions with \a thread_data_ptr
DLLLOCAL const QoreProgramLocation* take_runtime_call_location(void* thread_data_ptr);
//! as take_runtime_call_location(), and sets QCEF_WRITTEN_CALL in \a call_flags if the location is that of a call
//! expression
DLLLOCAL const QoreProgramLocation* take_runtime_call_location(void* thread_data_ptr, unsigned& call_flags);
//! Returns the runtime location for the frame of code that no call expression calls, and hides the call site
/** For a destructor, for example (see CodeEvaluationHelper): the call site, if any, is cleared, and the caller
    restores it through \a slot with \a prev when the code has run
*/
DLLLOCAL const QoreProgramLocation* hide_runtime_call_site(const QoreProgramLocation**& slot,
        const QoreProgramLocation*& prev);
DLLLOCAL const QoreProgramLocation* hide_runtime_call_site(void* thread_data_ptr, const QoreProgramLocation**& slot,
        const QoreProgramLocation*& prev);
//! Sets the location of the call that the current thread makes; returns the thread's data
/** @param loc the location of the call expression
    @param prev receives the previous call site, to be restored with restore_runtime_call_site() after the call
*/
DLLLOCAL void* set_runtime_call_site(const QoreProgramLocation* loc, const QoreProgramLocation*& prev);
//! Restores the call site after a call; see set_runtime_call_site()
DLLLOCAL void restore_runtime_call_site(void* thread_data, const QoreProgramLocation* prev);

//! Sets the Program of the caller for the next frame pushed on the current thread; returns the previous one
/** For a call that enters the callee's Program before the callee pushes the frame of the call itself (a native
    cross-module call, qore_rt_enter_cross_module_call()): the frame records \a pgm as the Program of its caller instead
    of the current Program, and clears it (qore#7101); restore it with restore_runtime_call_site_program() after the
    call
*/
DLLLOCAL QoreProgram* set_runtime_call_site_program(QoreProgram* pgm);
//! Restores the Program of the caller for the next frame; see set_runtime_call_site_program()
DLLLOCAL void restore_runtime_call_site_program(QoreProgram* prev);

//! Clears the call site for the helper's lifetime if requested, and restores it afterwards
/** For code that runs other code between a call site and the frame that takes it, such as the member initializers
    of an object that are evaluated before the frame of its constructor is created: only the calls that the code
    makes set a call site; without a request, as for code that makes no calls, the helper does nothing
*/
class QoreHideCallSiteHelper {
public:
    DLLLOCAL QoreHideCallSiteHelper(bool hide) : td(hide ? set_runtime_call_site(nullptr, prev) : nullptr) {
    }

    DLLLOCAL ~QoreHideCallSiteHelper() {
        if (td) {
            restore_runtime_call_site(td, prev);
        }
    }

    QoreHideCallSiteHelper(const QoreHideCallSiteHelper&) = delete;
    QoreHideCallSiteHelper& operator=(const QoreHideCallSiteHelper&) = delete;

private:
    const QoreProgramLocation* prev = nullptr;
    void* td;
};
//! Pushes a fully constructed location on the current thread's call stack
/** @param stack_loc the location; other threads can read it from now on, so it must not change afterwards
    @param current_stmt receives the thread's current statement, before the location is pushed
    @param current_pgm receives the program recorded for the location, before it is pushed: frame_pgm if given,
    otherwise the thread's current program
    @param frame_pgm the program to record for the location instead of the current one, if any

    @return the previous location, to be restored with update_runtime_stack_location()
*/
//! As update_get_runtime_stack_location() below, with the current thread's data (qore_get_thread_data()), for code
//! that makes several of these calls (qore#5725)
DLLLOCAL const QoreStackLocation* update_get_runtime_stack_location(void* thread_data_ptr,
        QoreStackLocation* stack_loc, const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        QoreProgram* frame_pgm);
DLLLOCAL const QoreStackLocation* update_get_runtime_stack_location(QoreStackLocation* stack_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm, QoreProgram* frame_pgm = nullptr);
//! As update_get_runtime_stack_location(), for the location of an external module
/** Such a location is pushed by QoreExternalRuntimeStackLocationHelper before the module's class is constructed (see
    design/call-stack-publication.md), so no virtual method of it may be called when it is pushed.
*/
DLLLOCAL const QoreStackLocation* update_get_runtime_external_stack_location(QoreStackLocation* stack_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm);
//! As update_get_runtime_stack_location(), and also sets the runtime location to the builtin location
DLLLOCAL const QoreStackLocation* update_get_runtime_stack_builtin_location(QoreStackLocation* stack_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm, const QoreProgramLocation*& old_runtime_loc,
        QoreProgram* frame_pgm = nullptr);
DLLLOCAL const QoreStackLocation* update_get_runtime_stack_builtin_location(void* thread_data_ptr,
        QoreStackLocation* stack_loc, const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        const QoreProgramLocation*& old_runtime_loc, QoreProgram* frame_pgm = nullptr);
DLLLOCAL void update_runtime_stack_location(const QoreStackLocation* stack_loc);
//! update_runtime_stack_location() with the current thread's data (qore_get_thread_data(); qore#5725)
DLLLOCAL void update_runtime_stack_location(void* thread_data_ptr, const QoreStackLocation* stack_loc);
DLLLOCAL void update_runtime_stack_location(const QoreStackLocation* stack_loc, const QoreProgramLocation* runtime_loc);
DLLLOCAL void update_runtime_stack_location(void* thread_data_ptr, const QoreStackLocation* stack_loc,
        const QoreProgramLocation* runtime_loc);

//! Returns the current thread's data, for push_native_call_stack_location() and pop_native_call_stack_location()
/** Native code gets it once when a function is entered, so a direct call makes no thread-local lookup. */
DLLLOCAL void* get_thread_data_for_native_calls();

//! Returns nullptr if the current thread has the given object and class context, otherwise the thread's data
/** For the default values of a call (qore#7066), which are evaluated in the context of the code that declared them:
    the thread's data is given to the CalleeContextHelper that switches to that context.  The thread's context is the
    one that the access checks read (runtime_get_class()) and the RuntimeConfig's, which must both be the given one
*/
DLLLOCAL void* runtime_thread_data_if_not_in_context(QoreObject* obj, const qore_class_private* cls);
//! Pushes the call stack location of a call that native code makes directly to native code
/** Returns the thread's current statement and program for the location, and its runtime location (the caller's),
    which pop_native_call_stack_location() restores.

    @param thread_data_ptr the current thread's data (get_thread_data_for_native_calls())
    @param call_loc the location of the call, or nullptr for the thread's current runtime location
    @param frame_loc receives the location of the frame: \a call_loc or the current runtime location
    @param callee_loc the runtime location from the push on, for a callee that runs inline at its body's location
    (AOT code), or nullptr if the callee sets its own

    @return the location that the pushed one replaces, to restore with pop_native_call_stack_location()
*/
DLLLOCAL const QoreStackLocation* push_native_call_stack_location(void* thread_data_ptr, QoreStackLocation* stack_loc,
        const QoreProgramLocation* call_loc, const QoreProgramLocation*& frame_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        const QoreProgramLocation*& runtime_loc, const QoreProgramLocation* callee_loc = nullptr);
//! As push_native_call_stack_location(), for a frame of AOT code: it records the Program of the caller of a native
//! cross-module call that entered the callee's Program before the frame was pushed (set_runtime_call_site_program())
DLLLOCAL const QoreStackLocation* push_aot_native_call_stack_location(void* thread_data_ptr, QoreStackLocation* stack_loc,
        const QoreProgramLocation* call_loc, const QoreProgramLocation*& frame_loc,
        const AbstractStatement*& current_stmt, QoreProgram*& current_pgm,
        const QoreProgramLocation*& runtime_loc, const QoreProgramLocation* callee_loc = nullptr);
//! Pops a location pushed by push_native_call_stack_location() and restores the caller's runtime location
DLLLOCAL void pop_native_call_stack_location(void* thread_data_ptr, const QoreStackLocation* stack_loc,
        const AbstractStatement* runtime_stmt, const QoreProgramLocation* runtime_loc);
//! Returns true if the location is the call stack frame of a call that AOT-compiled code makes directly to native code
/** Such a call has no frame on the stack of local variables (see QoreInternalStackLocation::hasLocalVarFrame())
*/
DLLLOCAL bool qore_is_aot_native_call_frame(const QoreStackLocation* loc);
//! Returns true if the location is one where AOT-compiled native code runs, or if it is not known
/** The location of a frame where code runs is one of AOT-compiled native code when the code runs as such, and one of
    the AST or the IR interpreter when the code runs there, as AOT-compiled code does with a debugger attached; the
    variables that AOT-compiled code keeps in native storage are on the stack of local variables only in the latter
    (see LocalVar::getAOTNativeStorage())
*/
DLLLOCAL bool qore_is_aot_code_location(const QoreProgramLocation* loc);

DLLLOCAL const QoreProgramLocation* get_runtime_location();
//! Sets the runtime statement, location and parse options of the current thread, and returns the previous ones
/** The new values are set in any case.

    @param xsink if not null, the stack is checked, and \c STACK-LIMIT-EXCEEDED is raised here if the thread's stack
    limit has been reached; null to set or restore a location without a stack check

    @return 0 if OK, -1 if the stack limit has been reached (only with \a xsink; the exception is raised in it)
*/
DLLLOCAL int swap_runtime_statement_location(ExceptionSink* xsink, const AbstractStatement* stmt,
        const QoreProgramLocation* loc, QoreParseOptions po, const AbstractStatement*& old_stmt,
        const QoreProgramLocation*& old_loc, QoreParseOptions& old_po);

//! Enters a compiled body in the caller's statement, with the callee's options and the usual stack check.
DLLLOCAL void enter_compiled_body_options(ExceptionSink* xsink, QoreParseOptions po,
        const AbstractStatement*& old_stmt, const QoreProgramLocation*& old_loc, QoreParseOptions& old_po);

//! Restores the statement, location and runtime parse options that enter_compiled_body_options() saved
/** As swap_runtime_statement_location() with them, which it is, without returning the values that it replaces (a
    caller that restores has no use for them): a fast call does not keep them in its frame, which is on each level of
    the IR interpreter's recursion (recursion-frame-budget.qtest)

    @param xsink if not null, the stack is checked, as swap_runtime_statement_location() checks it
*/
DLLLOCAL void restore_compiled_body_options(ExceptionSink* xsink, const AbstractStatement* stmt,
        const QoreProgramLocation* loc, QoreParseOptions po);

//! saves the thread's current statement, location and runtime parse options and sets only its runtime parse options
/** As swap_runtime_statement_location() with the thread's current statement and location, which it keeps, in one
    lookup of the thread's data and without a stack check; restored with update_runtime_statement_location()
*/
//! As swap_runtime_parse_options() below, with the current thread's data (qore_get_thread_data(); qore#5725)
DLLLOCAL void swap_runtime_parse_options(void* thread_data_ptr, const QoreParseOptions& po,
        const AbstractStatement*& old_stmt, const QoreProgramLocation*& old_loc, QoreParseOptions& old_po);
DLLLOCAL void swap_runtime_parse_options(const QoreParseOptions& po, const AbstractStatement*& old_stmt,
        const QoreProgramLocation*& old_loc, QoreParseOptions& old_po);

DLLLOCAL void swap_runtime_location(const QoreProgramLocation*loc, const AbstractStatement*& old_stmt,
        const QoreProgramLocation*& old_loc);
DLLLOCAL void update_runtime_statement_location(const AbstractStatement* stmt, const QoreProgramLocation* loc, const QoreParseOptions& po);
//! As update_runtime_statement_location() above, with the current thread's data (qore_get_thread_data(); qore#5725)
DLLLOCAL void update_runtime_statement_location(void* thread_data_ptr, const AbstractStatement* stmt,
        const QoreProgramLocation* loc, const QoreParseOptions& po);

DLLLOCAL void update_runtime_statement_location(const AbstractStatement* stmt, const QoreProgramLocation* loc);

//! Sets the runtime parse options of the thread for lowered top-level code (TopLevelStatementBlock::execIR())
/** As swap_runtime_parse_options(), in a function of its own: the per-statement path of the AST interpreter inlines
    update_runtime_statement_location(), and a caller added to the functions of that path changes the compiler's
    inlining decisions for it; restored with restore_toplevel_code_parse_options()
*/
DLLLOCAL void swap_toplevel_code_parse_options(const QoreParseOptions& po, const AbstractStatement*& old_stmt,
    const QoreProgramLocation*& old_loc, QoreParseOptions& old_po);

//! Sets the runtime parse options of the thread and of its RuntimeConfig for the lowered top-level code that follows
//! (QoreIROpcode::SetCodeParseOptions, qore#6293)
/** The options are restored by the caller of the top-level code, which saved them (TopLevelStatementBlock::execIR()
    and the run of top-level code compiled ahead of time)
*/
DLLLOCAL void set_toplevel_code_parse_options(const QoreParseOptions& po);

//! Returns true if code with the given options can run in the current frame: the thread's runtime options are those
//! that entering the code would set (enter_compiled_body_options())
DLLLOCAL bool runtime_parse_options_match(const QoreParseOptions& po);

//! Sets the runtime parse options of the thread for the lowered code of a function, method or closure that follows
//! (QoreIROpcode::SetCodeParseOptions)
/** The code of a module compiled ahead of time also keeps the restrictions that the module inherited from the Program
    that loaded it, as the options that the function starts with have them (attachAOTEntryStatementBlock()): those of
    the Program that the function's frame names, which is the one that compiled the code or, for some calls into
    another Program, that Program, with an override that has the restrictions of the call.  The
    options are restored by the runtime's call of the function; code whose options change is never called directly by
    native code (qore_ir_call_keeps_parse_options()).  As when a function is entered, the RuntimeConfig is unchanged.
*/
DLLLOCAL void set_function_parse_options(const QoreParseOptions& po);

//! Restores the runtime statement, location and parse options saved by swap_toplevel_code_parse_options()
DLLLOCAL void restore_toplevel_code_parse_options(const AbstractStatement* stmt, const QoreProgramLocation* loc,
    const QoreParseOptions& po);

//! Cached runtime location pointers for hot-loop optimization.
//! Avoids repeated TLS lookups (pthread_getspecific + std::map::find) per instruction.
struct RuntimeLocationCache {
    const QoreProgramLocation** loc_ptr;
    const AbstractStatement** stmt_ptr;
    void* thread_data;   //!< the thread's data, for push_native_call_stack_location()
};

//! Returns the thread's call site slot, the location of the call being made, from its runtime location slot
/** The call site follows the runtime location in the thread's data (see QoreRcCallSiteHelper), so IR and native code
    address it from the runtime location slot that they get once when a function is entered
*/
static inline const QoreProgramLocation** qore_call_site_slot(const QoreProgramLocation** loc_ptr) {
    return loc_ptr + 1;
}

//! Returns cached pointers to the current thread's runtime location fields.
//! Call once at function entry, then write through the pointers directly.
DLLLOCAL RuntimeLocationCache get_runtime_location_cache();

//! Returns a ref'd SandboxManager for the first program on the current thread's
//! program-context (call) stack that has an active manager, starting with the current
//! program and walking outward through enclosing caller programs; nullptr if none.
//! The caller owns the returned reference (deref via QoreSandboxManager::deref()).
/** This makes sandbox enforcement propagate across program boundaries: code in a
    Qore-language module (which executes in the module's own QoreProgram) invoked from a
    sandboxed application program inherits the caller's sandbox. */
DLLLOCAL QoreSandboxManager* qore_find_thread_sandbox_manager_ref();

//! returns true if a sandbox governs the calling code itself, not counting the sandbox that the thread inherited from
//! the code that started it
/** For Qore::Thread::ThreadCapabilityScope: whether code may set the capabilities of a thread is decided by that
    code (its Program and the Programs of its callers on the thread, including Programs sandboxed by their flag only,
    a continued operation's or a task's sandbox, and the provenance of the objects and callbacks it runs in), never
    by the sandbox of the thread's creator alone: a host's code that no sandbox governs sets the capabilities of the
    code it runs also in a thread that sandboxed code started.
*/
DLLLOCAL bool qore_scope_creator_is_sandboxed();

//! returns true if a restricting sandbox governs the calling code itself, not counting the sandbox that the thread
//! inherited from the code that started it (qore#7737)
/** As qore_scope_creator_is_sandboxed(), where only restricted code counts: a Program that
    qore_program_is_restricted() reports restricted and a sandbox that refuses uncontrolled APIs (a trusted, governed,
    sandbox does not); for Qore::Thread::ThreadCapabilityScope, whose capabilities trusted code sets
*/
DLLLOCAL bool qore_scope_creator_is_restricted();

//! Returns true if the provenance \a ctx of a callback or object is restricted (qore#7737)
/** True if the code that created it was restricted or acted for restricted code (QoreSandboxContext::restricted), if
    a manager that it records refuses uncontrolled APIs (a composition: if any member does), if it records
    functional-domain restrictions of the code that created it, or if it records sandboxed code without a manager
    (fails closed); provenance that only the code of trusted (governed) sandboxes recorded, for no restricted code, is
    not restricted
*/
DLLLOCAL bool qore_sandbox_context_is_restricted(const QoreSandboxContext* ctx);

//! Returns true if the provenance that an object records tells that code that a sandbox governs created it, false if it
//! records only the restrictions of its creator (qore#6948, qore#8245)
/** Code that only parse options restrict, with no sandbox, is treated as any code that no sandbox governs
*/
DLLLOCAL bool qore_provenance_is_sandbox_made(const QoreSandboxContext& ctx);

//! Returns true if a publication of code that no sandbox governs refuses an object that records the provenance \a ctx
//! for its creator: \a ctx names a sandbox, and not only trusted ones under no isolation domain (qore#6948, qore#9647)
/** Allocates nothing
*/
DLLLOCAL bool qore_provenance_refuses_host_publication(const QoreSandboxContext& ctx);

//! Returns qore_object_private::isCreatorRefusedByHostPublication() for \a cls and the current code without the
//! provenance frame \a frame, the innermost of the thread if it is in effect (qore#9647)
/** @throw std::bad_alloc
*/
DLLLOCAL bool qore_creator_refused_without_frame(const QoreSandboxProvenanceHelper& frame, const QoreClass& cls);

//! Returns why the calling code may not run ThreadCapabilityScope::call(), or nullptr if it may (qore#6737)
/** The call is bound to the frame of the code that makes it, so only that code is judged: it must be Qore code that
    calls the builtin directly (not a call reference to the builtin, which runs it for the reference's caller, nor
    another builtin, such as call_static_method()), and neither its Program nor the Program running on the thread
    may be restricted (qore_program_is_restricted(): by a manager that refuses uncontrolled APIs or by its flag;
    qore#7737).  Sandboxed callers further up the stack do not count, unlike for
    a scope object (qore_scope_creator_is_sandboxed()), whose set stays in effect after the call that creates it.

    @param call_name the call name of the builtin's own frame
*/
DLLLOCAL const char* thread_capability_call_refusal(const char* call_name);

//! Returns true if the code that calls this builtin is sandboxed: a Program that takes part in the call, or the
//! Program running on the thread; fails closed: true if the code that made the call is not known (qore#7907)
/** The Programs that take part in the call: the Program that the builtin's frame records, and those of the builtins
    that called it (a builtin that another builtin called in another Program, through Program::callFunction() or
    call_function() through it, records that Program in its frame, which is not the code that made the call; the
    outermost builtin frame records the Program of the code that called it), the Program of the expression of a
    background operator that called them, and the Program that compiled foreign calling code (qore#7202); code further
    up the stack does not count (qore#6737).  The code that made the call is not known without the builtin's own frame
    as the innermost one, when the call site is lost, when the sandbox provenance of a call reference or closure that
    the call entered does not govern a Program of the call, when the thread of a background expression inherited a
    sandbox that does not govern one, and when the builtin frames were called by a frame of another type (qore#7028)
*/
DLLLOCAL bool qore_builtin_caller_is_sandboxed();

//! Returns true if the code that calls this builtin is restricted (qore_program_is_restricted()): a Program that
//! takes part in the call, as for qore_builtin_caller_is_sandboxed(), or the Program running on the thread, or the
//! class of the calling code (qore#7737); fails closed: true if the code that made the call is not known (qore#7907)
DLLLOCAL bool qore_builtin_caller_is_restricted();

//! Returns true if a Program that takes part in the call of this builtin is restricted (qore_program_is_restricted()),
//! as for qore_builtin_caller_is_sandboxed(), without the Program running on the thread and the class of the calling
//! code; fails closed: true if the code that made the call is not known (qore#7907); false without thread data (a
//! call that no Qore thread makes), as qore_builtin_caller_is_restricted()
DLLLOCAL bool qore_builtin_call_has_restricted_program();

//! Returns the Program of the code that calls this builtin by the rule of the call-site API, or nullptr if it is not
//! established (qore#7907)
/** As qore_get_builtin_call_site_program() (qore#7028): the Program that compiled foreign calling code (qore#7202);
    otherwise the Program that the builtin's frame records if Qore code called the builtin directly, or through
    builtins that record the same Program, or if the expression of a background operator called it whose thread did
    not inherit a sandbox that does not govern that Program.  nullptr for a builtin that another builtin called in
    another Program (Program::callFunction(), or call_function() through it), whose frame records that Program; if
    the builtin's frame is not the innermost one; if the call site is lost; and if the sandbox provenance of a call
    reference or closure that the call entered does not govern the Program
*/
DLLLOCAL QoreProgram* qore_builtin_caller_program();

//! Returns true if the code that is calling this builtin is the code of a library module (qore#9135)
/** For a check that a builtin makes for its own caller: the innermost frame is the builtin's, whose Program is that of
    the code that called it, which must be a library module's (qore_program_is_library_module(): a module of a trusted
    module path; a module that a tenant or restricted code loaded from a path of its own is not); fails closed: false
    if the innermost frame is not a builtin's, if library code called the builtin for a call reference that other code
    created (the frame of qore_enter_foreign_call_reference_frame(): a reference to a builtin method, such as one to
    Datasource::exec(), that a borrower gave the library), or the code is code that restricted code created or
    declared
*/
DLLLOCAL bool qore_builtin_caller_is_library_code();

//! Returns true if the innermost frame of the thread is the frame of a builtin function or method (qore#7146)
/** In such a frame, the class context of the code that called the builtin is runtime_get_caller_class()
*/
DLLLOCAL bool qore_innermost_frame_is_builtin();

//! Adds the current Program and the Programs of the thread's stack of Program contexts to \a pgms, each once
//! (qore#7146)
/** The Programs whose views of the names of classes the code on the thread uses, such as the application's for library
    code that runs for it
*/
DLLLOCAL void qore_thread_program_stack(std::vector<QoreProgram*>& pgms);

#ifdef DEBUG
//! Debug-only: like qore_find_thread_sandbox_manager_ref(), and sets @a pgm_id to the ID of the Program the manager
//! was found on (0 if none); for the unit tests
DLLLOCAL QoreSandboxManager* qore_dbg_find_thread_sandbox_manager_ref(qore_program_id_t* pgm_id);
//! Debug-only: makes the next \a count barriers of library code (QoreModuleInitSandboxBarrierHelper(true)) on the
//! current thread fail to be recorded as if no memory could be allocated; 0 disarms it
DLLLOCAL void qore_dbg_fail_next_module_init_barrier_records(int count);
//! Debug-only: returns the number of active barriers of library code on the current thread that could not be recorded
DLLLOCAL unsigned qore_dbg_module_init_barrier_unrecorded();
//! Debug-only: makes the walks of the owner check of trusted code that acts for restricted code (see
//! qore_sandbox_owner_acts_for_restricted()) find \a sm on the current thread as well, though no frame of it is on the
//! thread, so that the filter that keeps the callers cannot place it; nullptr disarms it
DLLLOCAL void qore_dbg_set_acting_extra(QoreSandboxManager* sm);
#endif

//! Returns whether target is an enclosing caller reached only through user-module contexts.
/** Starts at the captured caller, ignoring context switches made by the reflection API itself.
    The first non-module Program is included but is never crossed. Cancellation is reported in xsink.
    That application may grant access to a target user module that it is at least as privileged as, so the modules
    act for it; for a class call, it may instead have imported the exact public user-module class; this
    permission is limited to the class and still compares the application's restricting domains.  The walk never
    crosses a module lifecycle barrier (see QoreModuleLifecycleBarrierHelper).
*/
DLLLOCAL bool qore_reflection_has_module_caller(const QoreProgram* caller, const QoreProgram* target,
    ExceptionSink* xsink, const QoreClass* cls = nullptr);

//! Returns the application Program that library module code runs for, or nullptr
/** Walks from the captured caller (a library module Program) through the contexts of library module code only, as
    qore_reflection_has_module_caller() does, and returns the first non-module Program: the code that the module
    chain runs for.  The Program is taken from the thread's call chain only.

    Fails closed, returning nullptr: if the caller is not library module code (see qore_program_is_library_module()),
    if a module initialization barrier (QoreModuleInitSandboxBarrierHelper) is active or could not be recorded, if a
    module lifecycle barrier (QoreModuleLifecycleBarrierHelper) is reached first or could not be recorded, if module
    code that is not library code is reached first, if no such Program is on the call chain (a thread that module
    code started), or if the walk is canceled (reported in xsink).
*/
DLLLOCAL const QoreProgram* qore_reflection_get_module_application_program(const QoreProgram* caller,
    ExceptionSink* xsink);

//! returns the effective parse options of the Program running on the current thread
/** These are the parse options of the current Program with the active runtime parse options override applied: the
    restrictions of the code a call is made for, without the options of the statement making the call (a module
    header's init closure, for example, is parsed with restricted options of its own)
*/
DLLLOCAL QoreParseOptions runtime_get_effective_program_parse_options();

//! the parse options that are functional-domain restrictions: not the positive options (PO_ALLOW_*) or PO_IN_MODULE
DLLLOCAL QoreParseOptions qore_restricting_domain_options();

//! returns the effective parse options of the caller of a user call that is about to be made
/** These are the options returned by runtime_get_effective_program_parse_options(), except for the first call made
    in the scope of a QoreCallbackCallerHelper while the Program that was running when it was created still runs:
    that call is made on behalf of the helper's Program, so the options are those of that Program
*/
DLLLOCAL QoreParseOptions runtime_take_call_caller_parse_options();

//! the code making a call, as decided when the options of the call are taken (qore#8634)
/** The domains that the library module of the code's Program declares relieve the restrictions of the module's own
    code only (qore_relieve_module_declared_domains()).  The relief uses the domains that the decision read (\a dom),
    never another load of them: the domains can be applied to a Program after the decision (a Program container that
    trusted code loads a library module into, Program::loadApplyToUserModule()), and the relief must not apply
    domains that the decision did not see (it fails closed, qore#8778)
*/
struct QoreCallerCode {
    //! the Program of the code making the call; nullptr for code that runs in the Program of a library module that
    //! declares functional domains but is not that module's own code (runtime_runs_library_own_code())
    const QoreProgram* pgm;
    //! the functional domains that the module of \a pgm declared when the decision was taken; the only domains that the
    //! relief lifts for the code; read only with a Program (qore_relieve_module_declared_domains()); in a call, a check
    //! can have set WRITTEN in it, so read it with getDomains()
    int64 dom;

    //! the bit of \a dom that means that the code calls with a call expression of its own (see setWritten())
    /** The bit of a parse option that is no functional domain, so that no module declares it.  A member of its own
        would make the stack frame of every call larger (qore/stack/recursion-frame-budget.qtest)
    */
    static constexpr int64 WRITTEN = PO_BROKEN_LIST_RANGE;
    static_assert(!(WRITTEN & QDOM_ALL));

    //! records that the code calls with a call expression of its own
    /** The frame of the called code took the location of the expression (QoreRcCallSiteHelper), which a call that
        builtin code makes, for a name given as a value for example (call_function(), call_object_method(),
        create_object()), does not have.  Only a call sets it, when it gives its code to a check
        (CodeEvaluationHelper::getCallerCode()), after the capture has set \a dom; without it, and in any other
        decision, the call is not a written one (fails closed; see qore_relieve_written_call())
    */
    DLLLOCAL void setWritten() {
        dom |= WRITTEN;
    }

    //! returns true if the code calls with a call expression of its own (see setWritten()); only with a Program
    DLLLOCAL bool isWritten() const {
        assert(pgm);
        return dom & WRITTEN;
    }

    //! returns the functional domains in \a dom; only with a Program
    DLLLOCAL int64 getDomains() const {
        assert(pgm);
        return dom & ~WRITTEN;
    }

    //! no code: no Program and no domains
    DLLLOCAL QoreCallerCode() : pgm(nullptr), dom(0) {
    }

    //! the tag of the constructor that leaves \a dom unset
    struct NoDomInit {};

    //! no code, with \a dom unset: for the member of a call (CodeEvaluationHelper) that the capture of the code making
    //! it sets, both fields together, before it is read; a store of \a dom on every call is saved, and \a dom is never
    //! read without a Program; such a value must not be copied before the capture sets it
    DLLLOCAL explicit QoreCallerCode(NoDomInit) : pgm(nullptr) {
    }
};

//! as runtime_take_call_caller_parse_options(), and returns the code making the call in \a code
/** \a code has no Program for code that runs in the Program of a library module that declares functional domains but
    is not that module's own code (runtime_runs_library_own_code(), qore#8634): the domains that the module declares
    relieve nothing for it (qore_relieve_module_declared_domains())
*/
DLLLOCAL QoreParseOptions runtime_take_call_caller_parse_options(QoreCallerCode& code);
DLLLOCAL QoreParseOptions runtime_take_call_caller_parse_options(void* thread_data_ptr, QoreCallerCode& code);
//! returns the options and the code (\a code) that runtime_take_call_caller_parse_options() would return, without
//! taking the Program that a callback is called for: for an operation that is decided as a call is but makes none,
//! such as a member access served by builtin code (qore#8026)
DLLLOCAL QoreParseOptions runtime_get_call_caller_parse_options(QoreCallerCode& code);

#ifdef DEBUG
//! a hook that the capture of the code making a call runs once it has read the domains for its decision, before it
//! returns them (runtime_take_call_caller_parse_options(), runtime_get_call_caller_parse_options(),
//! runtime_caller_code_program()), with the Program decided for: for the test of the relief that follows the decision
//! with domains applied in between (qore#8778, ut_module_trust_relief_uses_decided_domains() in lib/ql_debug.cpp)
typedef void (*qore_dbg_after_caller_code_decision_t)(const QoreProgram* pgm);
DLLLOCAL extern std::atomic<qore_dbg_after_caller_code_decision_t> qore_dbg_after_caller_code_decision;
#endif

//! returns the parse options of \a pgm with the active runtime parse options override applied
/** for a call that has already switched to the Program it runs in; \a pgm is the calling Program
*/
DLLLOCAL QoreParseOptions runtime_get_effective_parse_options_for(const QoreProgram* pgm);

//! returns the runtime parse options \a po without the restrictions that module code inherits from its caller
/** Module code runs with the restrictions of its caller as well as its own (see
    qore_compose_module_call_parse_options()), but a builtin variant flagged with @ref QCF_OWN_PROGRAM_STATE changes
    only the state of the Program running it on the current thread: called by module code running in its own Program,
    it can reach only the module's own state, which the caller cannot reach in any case, so it is checked against
    \a po without the restrictions inherited from the caller.  In every other context, \a po is returned unchanged.

    The module's own restrictions are those of its Program: a restriction that module code sets for a block of its own
    with %push-parse-options and that its caller also has applies to such a variant only when the variant is resolved
    when the module is parsed.

    @param po the thread's runtime parse options (runtime_get_parse_options())
*/
DLLLOCAL QoreParseOptions runtime_get_own_program_state_parse_options(const QoreParseOptions& po);

//! returns true if module code called from \a caller_pgm runs with the restrictions of its caller
/** Module code runs with its own Program's options, and only the sandbox (the SandboxManager of its callers) governs
    it at run time, unless the calling context is sandboxed: then it also runs with the restrictions of its caller
    (see qore_get_module_call_runtime_po_override()).  The calling context is sandboxed if:
    - \a caller_pgm or the Program running on the thread is sandboxed (qore_program_is_sandboxed()),
    - the thread runs for sandboxed code: it inherited or applied a captured sandbox (a thread that sandboxed code
      started, a pool task or an asynchronous operation submitted by it), or
    - module code already runs for a sandboxed caller (QoreCallParseOptionsOverride::sandboxed), whose restrictions
      pass on to the module code it calls, also through module code whose own options have them already
*/
DLLLOCAL bool runtime_module_call_inherits_caller_restrictions(const QoreProgram* caller_pgm);

//! Runs the process-end callbacks of the modules once (see qore_register_process_end_callback(), qore#7191)
/** Called by qore_cleanup() (#QPE_CLEANUP) and qore_exit_process() (#QPE_EXIT, #QPE_QUICK_EXIT)
*/
DLLLOCAL void qore_run_process_end_callbacks(qore_process_end_e reason);

//! returns the data of the current thread, for the functions that take it to look it up only once
DLLLOCAL ThreadData* qore_get_thread_data();

//! runtime_module_call_inherits_caller_restrictions() for the data of the current thread, \a td
DLLLOCAL bool runtime_module_call_inherits_caller_restrictions(ThreadData* td, const QoreProgram* caller_pgm);

//! returns the effective parse options of \a pgm for the current thread, whose data is \a td; see
//! runtime_get_effective_parse_options_for()
DLLLOCAL QoreParseOptions runtime_get_effective_parse_options_for(ThreadData* td, const QoreProgram* pgm);

//! returns the ID of the application Program that module code calling from \a caller_pgm runs for
/** If module code already runs for the recorded application (including 0 on a module-started thread) of a sandboxed
    caller, with the caller's restrictions or with its sandbox alone (qore#8704), or the code runs directly in a
    reflection call of a sandboxed caller with a recorded application (QoreRuntimePoState::reflection_app, qore#8682),
    it is that application; otherwise it is \a caller_pgm, or 0 if
    there is none
*/
DLLLOCAL qore_program_id_t runtime_get_module_call_app_id(const QoreProgram* caller_pgm);

//! Returns true if the current thread's code has elevated explicitly out of the sandbox of its callers
/** True inside SandboxManager::callWithSystemPolicy() or a capability of SandboxManager::createSystemPolicyCall() (a
    policy barrier), unless a sandboxed Program was entered inside the barrier or the policy of a sandbox governs the
    code that runs there (the provenance of code created by sandboxed code) (qore#7148)
*/
DLLLOCAL bool qore_sandbox_policy_elevated();

//! Returns true if trusted code that is not module code acts for the application of the sandboxed code it runs for
/** Host Program code that runs for sandboxed code acts for the application of that sandboxed code (qore#7148), set in
    \a app_id, which is, in this order:
    - the sandboxed caller that a parse, a commit, a call reference or a module load hid (QoreCallerSandboxHelper,
      the application that its caller acted for), as in qore_caller_is_sandboxed(), and then the innermost sandboxed
      Program entered on the thread's call stack: the sandboxed code that called the host code
    - none (QORE_NO_PROGRAM_ID) in a thread that module code started, whose work can serve every caller of the module,
      unless it continues an operation or a task, and in work that continues a context captured for no application
      (QoreSandboxContext::app_id)
    - the application of the innermost provenance frame: that which the code that created the object or the closure
      that runs acted for (QoreSandboxContext::app_id)
    - \a callback_app: the application of the operation whose callback runs, if any
    - the application that the code that submitted the operation or the task that the thread continues, or that started
      the thread, acted for (QoreSandboxContext::app_id)
    - none (QORE_NO_PROGRAM_ID) if a sandbox governs the code that names no Program

    It returns false (the code acts for its own Program's application) if no sandbox governs the code and no callback of
    an operation runs (\a callback_app), if it runs for a SandboxManager::callGoverned() call, whose application it
    has, or if it elevated explicitly (qore_sandbox_policy_elevated()); qore_host_code_app_id() checks the explicit
    elevation first.

    @param app_id set to the application if the function returns true
    @param host the host Program whose code runs or calls module code (the current Program can be the module's)
    @param callback_app the application of the operation whose callback runs on the thread, or nullptr
    @param sandboxed the result of qore_caller_is_sandboxed() if the caller has it, or -1
*/
DLLLOCAL bool qore_host_code_sandboxed_app_id(qore_program_id_t& app_id, const QoreProgram* host,
        const qore_program_id_t* callback_app, int sandboxed = -1);

//! Returns the application that the code of the given host Program (not a module, not sandboxed) acts for (qore#7148)
/** Its own Program's application where it elevated explicitly (qore_sandbox_policy_elevated()), otherwise that of the
    sandboxed code that it runs for (qore_host_code_sandboxed_app_id()), or its own Program's application where it runs
    for none; also for the module code that it calls (the application that a module call records), so that host code
    cannot act for its own application by delegating to module code

    @param host the host Program whose code runs or calls
    @param sandboxed the result of qore_caller_is_sandboxed() if the caller has it, or -1
*/
DLLLOCAL qore_program_id_t qore_host_code_app_id(const QoreProgram* host, int sandboxed = -1);

//! Returns the application that module code called by non-module trusted host \a caller acts for under a sandbox
/** Like qore_host_code_app_id(caller, 1), except that when module code itself pushed a policy barrier
    (SandboxManager::callWithSystemPolicy() or SandboxManager::createSystemPolicyCall()) below an un-elevated outer
    host or helper Program, that outer Program is not treated as elevated (qore#7148, qore#8682)

    @param caller the non-module, non-sandboxed caller Program found for the running module code
*/
DLLLOCAL qore_program_id_t qore_module_host_caller_app_id(const QoreProgram* caller);

//! Returns the application of the operation whose callback runs on the thread, or nullptr if none runs (qore#7010)
DLLLOCAL const qore_program_id_t* qore_aio_callback_app_id();

//! the application that the code of a callback of an operation runs for (qore#7010)
DLLLOCAL extern thread_local constinit qore_program_id_t aio_callback_app_id;
DLLLOCAL extern thread_local constinit bool aio_callback_app_set;

//! Sets the application that the code of a callback of an operation runs for while it exists (qore#7010)
/** The callback (the operation's step, completion, abort, stream data or result, or a timer's code) runs on a
    worker thread for the application that the operation was submitted for (see AsyncIoControllerPriv::callerAppId()):
    an operation that it submits belongs to that application, also when no Program of the application is on the
    thread's stack
*/
class AioCallbackAppScope {
public:
    DLLLOCAL explicit AioCallbackAppScope(qore_program_id_t app_id);
    DLLLOCAL ~AioCallbackAppScope();

private:
    qore_program_id_t old_id;
    bool old_set;
};

//! Returns the application that the calling code acts for in the ownership checks of the async I/O controller
/** AsyncIoControllerPriv::callerAppId(): the application Program's ID, QORE_NO_PROGRAM_ID for no application; recorded
    in the contexts that the code captures, so that the work that it hands off acts for the same application (qore#7148)
*/
DLLLOCAL qore_program_id_t qore_aio_caller_app_id(int sandboxed = -1);

//! returns true if module code runs in its own Program for an application with restrictions
/** @param app_pgm_id set to the ID of the application Program that the module code runs for

    In this context, builtin variants flagged with @ref QCF_MODULE_OWNED are checked without the restrictions that
    the module code inherits from its caller, and check what they act on themselves (see
    qore_check_module_owned_code())
*/
DLLLOCAL bool runtime_get_module_caller_app(qore_program_id_t& app_pgm_id);

//! returns the ID of the application Program that module code runs for when a sandboxed caller called it, or 0
/** The module code of a call by a sandboxed caller (see runtime_module_call_inherits_caller_restrictions()), also of
    one whose caller has no restrictions that the module does not have, records the application of its caller
    (qore#7010), as does a builtin called directly through reflection on a module Program (QoreRuntimePoState::
    reflection_app, qore#8682); 0 if the code that runs is not such code or runs for no application
*/
DLLLOCAL qore_program_id_t runtime_get_sandboxed_module_call_app_id();

//! returns the generation of the work that the current thread runs: unique in the process, unlike its TID (qore#7010)
/** A thread runs work of its own generation, which it is given when it is created; while it runs a work item of other
    code (a task of a ThreadPool, the callback of a timer or of an operation of the async I/O controller, a signal
    handler, a handler of a Program that runs for every thread that enters it), the generation of that work, which the
    work item carries (QoreThreadRuntimeParseOptions::work_gen, QoreSandboxContext::work_gen) and
    QoreThreadRuntimeParseOptionsHelper or QoreWorkGenerationHelper installs: a pooled or reused thread does not share
    one generation between the work of different callers
*/
DLLLOCAL uint64_t runtime_get_thread_generation();

//! returns a new work generation, unique in the process (qore#7010)
DLLLOCAL uint64_t qore_new_work_generation();

//! Makes the current thread run work of the given generation while it exists (qore#7010)
/** See runtime_get_thread_generation(); restores the generation in effect before when it is destroyed
*/
class QoreWorkGenerationHelper {
public:
    //! installs \a gen; leaves the generation in effect if \a gen is 0
    DLLLOCAL QoreWorkGenerationHelper(uint64_t gen);

    DLLLOCAL ~QoreWorkGenerationHelper();

    DLLLOCAL QoreWorkGenerationHelper(const QoreWorkGenerationHelper&) = delete;
    DLLLOCAL QoreWorkGenerationHelper& operator=(const QoreWorkGenerationHelper&) = delete;

private:
    //! the thread's data, if a generation was installed
    ThreadData* td = nullptr;
    //! the generation in effect before
    uint64_t old_gen = 0;
};

//! returns the ID of the application Program that the module code of a call by a sandboxed caller runs for
/** The caller's application; for module code that calls module code for a sandboxed caller, the one that the calling
    module code runs for (qore#7010); 0 (none recorded) for module code that calls module code for no recorded
    application, as a module is no application
*/
DLLLOCAL qore_program_id_t runtime_get_sandboxed_call_app_id(ThreadData* td, const QoreProgram* caller_pgm);

//! returns true if the calling code runs under a module initialization barrier: in the initialization of library code
//! or in a trusted build (see QoreModuleInitSandboxBarrierHelper), unless a lift applies
DLLLOCAL bool qore_runtime_under_library_init_barrier();

//! Enters a capability scope of the current thread (qorus#867, design/thread-capability-scope.md)
/** The thread's set becomes \a caps merged over the current set, or \a caps only with \a replace.

    @param level set to the level of the scope, for thread_pop_capability_scope()
    @param gen set to the identity of the scope, for thread_pop_capability_scope()

    @return 0 for OK, -1 if an exception was raised
*/
DLLLOCAL int thread_push_capability_scope(const QoreHashNode* caps, bool replace, size_t& level, uint64_t& gen,
    ExceptionSink* xsink);

//! Leaves a capability scope, and the scopes still open inside it, if it is open in the current thread
DLLLOCAL void thread_pop_capability_scope(size_t level, uint64_t gen, ExceptionSink* xsink);

//! Returns the current thread's capability set with a reference, or nullptr if it has none
DLLLOCAL QoreHashNode* thread_get_capabilities();

//! checks code that a builtin variant flagged with @ref QCF_MODULE_OWNED runs for module code
/** Module code that runs in its own Program for a caller with restrictions may run code asynchronously, or with
    thread cancellation deferred, only if the code's own Program allows what the caller may not: the module's own
    closures run, while a restricted caller's own closure, a call reference to a builtin, and non-callable data
    (which a process-wide callback would receive) are refused.  This keeps the caller's restrictions: the caller
    cannot use module code to run its own code in another thread or to escape a cancellation request.  In every
    other context, nothing is checked.

    This is the only place that implements the rule.

    @param code the code to check (or the non-callable value that would be delivered instead)
    @param domain the functional domain of the variant; thread control is always required as well
    @param name the name of the builtin, for the exception
    @param action what the builtin does with the code, for the exception (ex: \c "schedule")
    @param xsink raises \c INVALID-FUNCTION-ACCESS if the code may not be run for the caller

    @return 0 if the code may be run, -1 if an exception was raised
*/
DLLLOCAL int qore_check_module_owned_code(const QoreValue code, int64 domain, const char* name, const char* action,
        ExceptionSink* xsink);

//! checks code that a builtin variant flagged with @ref QCF_MODULE_OWNED runs for module code; see above
DLLLOCAL int qore_check_module_owned_code(const ResolvedCallReferenceNode* code, int64 domain, const char* name,
        const char* action, ExceptionSink* xsink);

//! refuses the start of a thread for code that the sandboxes of more than one isolation domain govern together
/** Such code belongs to no tenant, and the thread would keep their composite for good (qore#7009).  A thread that is
    started with @ref QTF_NO_SANDBOX_INHERIT serves every caller and keeps nothing that governs code of the code that
    starts it, so q_start_thread() does not ask this for it (a worker of a pool counts against the thread limits of the
    code that submitted the task that it was started for until it ends, which gives no right to any code); what keeps
    the sandbox of its creator in another way asks it itself (the constructor of
    @ref Qore::Thread::ThreadPool "ThreadPool", whose threads count against that sandbox).

    @param xsink raises \c SANDBOX-ISOLATION-ERROR if the thread may not be started

    @return 0 if the thread may be started, -1 if an exception was raised
*/
DLLLOCAL int qore_check_thread_start_isolation(ExceptionSink* xsink);

//! refuses a callable or object that code restricted from a thread domain authored, to be run in another thread
/** A closure, call reference or object of code that may not control threads (\c PO_NO_THREAD_CONTROL), or that may
    not use the thread classes (\c PO_NO_THREAD_CLASSES) for an API of that domain, is not run in another thread,
    whichever code passes it on: module code that is given such code cannot start a thread for code that cannot
    start one itself (qore#7056).  The code that authored the value decides (qore_callable_authored_restrictions_po()):
    a closure, call reference or object that module code creates for a restricted caller is the module's capability,
    which the caller's sandbox governs.  Values of unrestricted code and values that are not callable pass.

    This is the only place that implements the rule: the builtins that run code in another thread (the background
    operator, ThreadPool, AsyncIoController, ...) and Qore::check_thread_callable() call it.

    @param v the callable or object to check
    @param domain the thread domains of the API: \c QDOM_THREAD_CONTROL and/or \c QDOM_THREAD_CLASS
    @param name the name of the API, for the exception
    @param xsink raises \c PERMISSION-DENIED if the value may not run in another thread

    @return 0 if the value may be run in another thread, -1 if an exception was raised
*/
DLLLOCAL int qore_check_thread_callable(const QoreValue v, int64 domain, const char* name, ExceptionSink* xsink);

//! refuses code that code restricted from a thread domain authored, to be run in another thread; see above
DLLLOCAL int qore_check_thread_callable(const ResolvedCallReferenceNode* code, int64 domain, const char* name,
        ExceptionSink* xsink);

//! Refuses user code of a Program that may not control threads, called by the expression of the background operator
/** The background operator checks the code that its expression calls when the thread starts, if it is a value then
    (qore_check_thread_callable()); code that the expression computes in the new thread (a callable that an operator,
    an index, a call or a global variable gives, or that call_function() or call_object_method() calls) is checked
    when it is called: a call made by the expression itself, with only builtin frames between the call and the
    expression, of the code of a Program, other than a module's, that may not control threads (PO_NO_THREAD_CONTROL)
    raises \c PERMISSION-DENIED in the new thread and is not made.  Code that the functions and methods that the
    expression calls call is not checked: module code that calls its caller's code (qore#7087).

    Called by every path that enters the Program of user code for a call.

    @param code_pgm the Program of the code called
    @param callee_frame_pushed true if the call's own frame is the current frame (it is pushed before the Program is
    entered), false if it is pushed after
    @param xsink raises \c PERMISSION-DENIED if the call is refused

    @return 0 if the call may be made, -1 if an exception was raised
*/
DLLLOCAL int qore_check_background_direct_entry(const QoreProgram* code_pgm, bool callee_frame_pushed,
        ExceptionSink* xsink);
//! qore_check_background_direct_entry() with the current thread's data (qore_get_thread_data())
DLLLOCAL int qore_check_background_direct_entry(const ThreadData* td, const QoreProgram* code_pgm,
        bool callee_frame_pushed, ExceptionSink* xsink);

//! returns true if the expression of the background operator that started the thread makes the call itself
/** For a path that gives the result of a call without entering the Program of its code, before a frame of the call is
    pushed: it leaves such a call to a path that makes the check above (qore#7087).  A call made by code that the
    expression calls is not checked, so it is not left to another path.
*/
DLLLOCAL bool qore_background_expression_makes_call();

//! Refuses a callable or object authored by code that may not control threads, called by the background expression
/** As qore_check_background_direct_entry(), for a call reference or a method call on an object before its call: a
    reference that such code created to the code of another Program or to builtin code (qore#7087)

    @return 0 if the call may be made, -1 if an exception was raised
*/
DLLLOCAL int qore_check_background_direct_callable(const QoreValue v, ExceptionSink* xsink);

//! Refuses the next call if the expression of the background operator makes it itself (see above)
/** For a call reference that code that may not control threads created, to the code of another Program or builtin
    code (qore#7087)

    @return 0 if the call may be made, -1 if an exception was raised
*/
DLLLOCAL int qore_check_background_direct_call(ExceptionSink* xsink);

//! Returns true if the code running on the current thread is not trusted to choose library code
/** Code that a sandbox governs, and code whose runtime parse options restrict a functional domain (other than the
    in-module domain of module Programs).  Such code cannot change the process-wide module path, nor replace or
    choose the modules that library code uses (see QoreModuleManager::isTrustedModulePath()).
*/
DLLLOCAL bool qore_caller_is_untrusted();

//! As qore_caller_is_untrusted(), for a builtin method that asks who called it on \a self
/** The sandbox of the code that created \a self does not count for the call alone: a trusted caller stays trusted when
    it calls a method of an object that sandboxed code created
*/
DLLLOCAL bool qore_method_caller_is_untrusted(const QoreObject& self);

//! Returns true if the code running on the current thread is not trusted to choose or replace a module for the code
//! that uses it later (qore#7745, qore#7860)
/** Code that qore_caller_is_untrusted() reports untrusted, any sandbox manager, also a trusted (governed) one, as for
    the other process-wide registrations (qore#7745): it cannot replace a module of the module path, and a module
    that it chooses is its own (a tenant-chosen module), governed by its sandbox; a module of the module path that it
    loads by name is still library code.

    Also true if code with functional-domain restrictions is on the call stack
    (qore_caller_program_creation_restrictions(), without the target Program of the module load itself), also below
    the module or library code that loads the module for it, whose Program takes them: the module that it chooses is
    the restricted code's own (a tenant-chosen module), cannot replace a module of the module path, and is not loaded
    as library code for a trusted loader on the stack above it (qore#7860).

    Fails closed: true if the sandboxes or the restrictions cannot be resolved.
*/
DLLLOCAL bool qore_caller_is_untrusted_module_loader();

//! returns true if the target Program of the innermost parse or module load in another Program has restrictions,
//! while it is the current Program in the same Program context (qore#7908)
/** qore_caller_is_untrusted_module_loader() leaves that Program out: trusted code that parses code in a restricted
    Program or loads a module into it is the loader.  A module that the search for a name finds in a module directory
    that the target's code added to its own module path is still that code's choice (it cannot take the name of a
    library module and is otherwise the target's own), and library code loaded for the target is loaded as for its
    code; this is the walk of the restrictions of the calling code with the target counted (fails closed)
*/
DLLLOCAL bool qore_switch_target_is_untrusted_module_loader();

//! returns true if qore_caller_is_untrusted_module_loader() or qore_switch_target_is_untrusted_module_loader() does
/** Library code that trusted code loads for a restricted target Program is loaded as for that Program's own code: it
    does not take the target's module paths, defines or other choices, and is initialized as library code that code
    that is not trusted loaded (qore#7908); fails closed
*/
DLLLOCAL bool qore_caller_or_switch_target_is_untrusted_module_loader();

//! returns true while library code that untrusted code loaded is initialized on the current thread (qore#7566)
DLLLOCAL bool qore_caller_in_untrusted_module_init();

//! Returns the sandbox of the code running on the current thread, if any, for the modules that it chooses
/** the caller owns the reference returned; see QoreAbstractModule::isTenantChosen()
*/
DLLLOCAL QoreSandboxManager* qore_caller_sandbox_ref();

//! Returns the sandbox of the code running on the current thread for all purposes and for policy checks
/** \a sm is the manager that qore_caller_sandbox_ref() returns, \a policy_sm the manager that a policy check of the
    same code resolves (qore_find_thread_sandbox_policy_manager_ref()): none under a policy barrier or a system-policy
    capability; for the sandbox that a Program keeps of the code that creates it or adds code to it.  The caller owns
    the references returned; may throw std::bad_alloc, and then returns none
*/
DLLLOCAL void qore_caller_sandbox_refs(QoreSandboxManager*& sm, QoreSandboxManager*& policy_sm);

//! the Program ID returned when there is no Program
#define QORE_NO_PROGRAM_ID (~(qore_program_id_t)0)

//! Returns the ID of the Program of the code running on the current thread, for the modules that it chooses
/** That is the Program of the code that loaded library code while it is initialized, and for the code of a module that
    such code chose the Program that the module belongs to (qore_module_owner_program_id()); QORE_NO_PROGRAM_ID if there
    is none; see QoreAbstractModule::isTenantChosen()
*/
DLLLOCAL qore_program_id_t qore_caller_owner_program_id();

//! Returns the ID of the Program that the code of a module that the code running on the current thread chooses acts for
/** The Program of that code, or, if it is itself the code of such a module, the Program that its module belongs to.
    QORE_NO_PROGRAM_ID, so that the code of the module acts for the module's own Program only, if the code can choose
    modules for more than one caller: any other module, library code included, code that is not restricted itself
    but loads a module for restricted code, and code that runs for restricted code of another Program
*/
DLLLOCAL qore_program_id_t qore_module_owner_program_id();

//! Returns true while library code that code that is not trusted loaded is initialized on the current thread
/** see QoreModuleInitSandboxBarrierHelper
*/
DLLLOCAL bool qore_module_init_untrusted_loader();

//! Returns true while library code is initialized on the current thread, and no module that is not library code
/** see QoreModuleInitSandboxBarrierHelper
*/
DLLLOCAL bool qore_module_init_library();

//! records \a pgm as the Program of the library module whose initialization the innermost barrier is for
/** Called when the Program of a library module is created under its barrier (see
    QoreModuleInitSandboxBarrierHelper); the first one created is the module's (qore#6337)
*/
DLLLOCAL void qore_module_init_set_program(const QoreProgram* pgm);

//! forgets \a pgm as the Program of the library module of the innermost barrier, if it was recorded there
/** For the Program of a compiled module that its initialization recorded although its own load is not library code
    (see QoreModuleManager::loadBinaryModuleFromDesc(), qore#7361)
*/
DLLLOCAL void qore_module_init_unset_program(const QoreProgram* pgm);

//! returns true while the initialization of a compiled module whose own load is not library code runs in this thread
/** Its load is the innermost one (a module that it loads has a load of its own): no library code is initialized
    then, so its Program does not take the library mark nor is it recorded as the Program of an enclosing library
    module's initialization (see QoreModuleManager::loadBinaryModuleFromDesc(), qore#7361)
*/
DLLLOCAL bool qore_module_load_untrusted_aot_init();

//! returns true if a closure of \a pgm created now is created by the initialization of its library module
/** That is, the innermost module initialization barrier is the one of the library module whose Program is \a pgm;
    such a closure can be run later as deferred module initialization (call_module_init_closure(), qore#6337)
*/
DLLLOCAL bool qore_module_init_closure_creation(const QoreProgram* pgm);

//! Returns the sandbox that governs a module that is not library code, loaded while library code is initialized
/** That is the sandbox of the code that loaded the library code, if it is not trusted; the caller owns the
    reference returned; see QoreModuleInitSandboxBarrierHelper
*/
DLLLOCAL QoreSandboxManager* qore_module_init_lift_manager_ref();

//! Runs the initialization of a module from a trusted module directory with no sandbox provenance
/** While it exists, sandbox resolution for every purpose (interrupts, limits, policy and the provenance of what
    is created) does not look beyond the code that loads the module: not at the Programs that were current when it
    was created, nor at the provenance, continued-operation or inherited sandbox contexts that the thread had then.
    A Program entered inside it with a sandbox manager of its own still governs the code that runs in it, as does
    the provenance of the objects and callbacks that the code uses.

    The module manager creates it only for a module whose file is in a directory of the process-wide module path
    (see QoreModuleManager::isTrustedModulePath()), never for a module that a caller chose by path or through its own
    module paths, so that library code is initialized as library code, also when sandboxed code loads it first:
    its static initializers and init closure belong to no sandbox, and so do the objects they create.  Every later
    call into the module is governed by its caller as any other call.
*/
//! The memory accounting of a trusted build (SandboxManager::createTrustedBuildCall()) while the object exists
/** The memory that the build's own code allocates is charged to no call, the caller's code that it calls to the
    caller's call budget (see QoreSandboxBudgetStack::suspendCharge()), and the continuations of its work capture none
    of the caller's budgets
*/
//! Raises \c SANDBOX-ISOLATION-ERROR and returns -1 if the thread entered the code of another tenant in a trusted build
//! (see QoreSandboxBudgetStack::isIsolationRefused()), else returns 0 (qore#6536)
DLLLOCAL int qore_sandbox_check_isolation(ExceptionSink* xsink, const char* operation);
DLLLOCAL int qore_sandbox_check_isolation(void* thread_data_ptr, ExceptionSink* xsink, const char* operation);

//! Returns the isolation domain of the caller of the innermost trusted build of the thread, or nullptr (qore#6536)
DLLLOCAL const std::string* qore_sandbox_build_caller_domain();

//! Raises \c SANDBOX-ISOLATION-ERROR and returns -1 if the isolation of the thread's trusted build refuses the
//! sandboxes of \a pgm, else returns 0 (qore#6536); with \a xsink nullptr, only returns -1 without an exception
DLLLOCAL int qore_sandbox_check_program_isolation(QoreProgram* pgm, ExceptionSink* xsink, const char* operation);

//! Returns true if the thread runs a trusted build that has an isolation, in which another tenant's Program is
//! refused (qore#6536)
DLLLOCAL bool qore_sandbox_isolation_active();

//! Returns true if the thread may run a trusted build that has an isolation: qore_sandbox_isolation_active(), checked
//! only while an isolation exists in the process (qore_sandbox_isolations), so that it costs one load otherwise
/** A method call cache that skips the lookup of the method by name, which refuses the Program of the object's class
    if the isolation refuses it (qore_class_private::getMethodForEval()), is not used then (qore#8466)
*/
DLLLOCAL inline bool qore_sandbox_isolation_maybe_active() {
    return qore_sandbox_isolations.load(std::memory_order_relaxed) && qore_sandbox_isolation_active();
}

//! Takes the Program container \a pgm of a module from its object \a obj, which is deleted, after the isolation check
/** @return the container, which the caller owns, or nullptr with an exception in \a xsink (the object is not deleted
    if the isolation refuses \a pgm; qore#6536)
*/
DLLLOCAL QoreProgram* qore_take_module_container(const QoreObject* obj, QoreProgram* pgm, ExceptionSink* xsink);

//! The check of qore_sandbox_isolation_refused() while a thread has a refused entry (qore#7009)
/** Out of line and cold, so that the fast paths that check qore_sandbox_isolation_refused() stay small enough to be
    inlined
*/
DLLLOCAL __attribute__((noinline, cold)) bool qore_sandbox_isolation_refused_slow();

//! Returns true if the thread entered the code of another tenant in a trusted build: a fast path that would run code
//! inline declines, so that the regular call path raises the error (qore#6536)
DLLLOCAL inline bool qore_sandbox_isolation_refused() {
    return qore_sandbox_refused_threads.load(std::memory_order_relaxed) && qore_sandbox_isolation_refused_slow();
}

class QoreTrustedBuildChargeHelper {
public:
    //! Starts it; established() is false if it could not be recorded for lack of memory
    /** @param creator the Program that created the capability, or nullptr: its sandboxes are entered in the build,
        so that its memory limit governs the build also when its own code called the capability (it is current
        already, so entering it does not enter its sandboxes again)
        @param callers the sandboxes that governed the caller before the build's barrier was set (a referenced manager
        or composite, which the helper takes over), or nullptr: the code that they govern is the caller's code (see
        QoreSandboxBudgetStack::suspendCharge())
    */
    DLLLOCAL QoreTrustedBuildChargeHelper(QoreProgram* creator, QoreSandboxManager* callers);
    DLLLOCAL ~QoreTrustedBuildChargeHelper();

    //! returns true if the accounting is in effect
    DLLLOCAL bool established() const {
        return started;
    }

    DLLLOCAL QoreTrustedBuildChargeHelper(const QoreTrustedBuildChargeHelper&) = delete;
    DLLLOCAL QoreTrustedBuildChargeHelper& operator=(const QoreTrustedBuildChargeHelper&) = delete;

private:
    //! the sandboxes of the caller (referenced), or nullptr
    QoreSandboxManager* callers;
    bool started = false;
    //! what ThreadData::noteBeforeSuspend() returned
    bool seen_before = false;
    //! the TID of the thread
    int tid = 0;
};

//! A Program whose restrictions a QoreProgramCreationRecord leaves out (qore#7039)
struct QoreProgramCreationExemption {
    //! the ID of the Program
    qore_program_id_t id;
    //! true if the record is for module code (the methods of an object of a module's class, a call reference to
    //! module code): the Program's restrictions are left out only while it is not sandboxed, as module code that a
    //! sandboxed Program calls runs with them (see runtime_module_call_inherits_caller_restrictions())
    bool module_code;

    DLLLOCAL bool operator==(const QoreProgramCreationExemption& other) const {
        return id == other.id && module_code == other.module_code;
    }
};

//! The Programs whose restrictions a QoreProgramCreationRecord leaves out; immutable once made
typedef std::vector<QoreProgramCreationExemption> QoreProgramCreationExemptionList;

//! The restrictions that a Program that the code that runs now would create takes, recorded for code that runs later
//! where that code is not on the stack (qore#7039)
/** Recorded for a thread that the code starts, the work that it submits (ThreadData::thread_caller_restrictions and
    its lent-to restrictions), and the objects and call references that it creates whose code runs where it is not on
    the stack (QoreSandboxContext::origin_restrictions): the creation of a Program and the parsing of code in one count
    these instead of those restrictions, as they would for that code itself (see
    qore_resolve_program_creation_record()).

    The restrictions of a Program with PO_NO_CHILD_PO_RESTRICTIONS whose code is not restricted sandboxed code do not
    count, as that code could create such a Program itself; such a Program is recorded in \a exempt, and the record
    holds only while each of them still may lift the restrictions of its children (holds()): its sandbox can be
    tightened, or one added, after the record was made.  A record that does not hold, or that was not made (also when
    the resolution failed), gives the restrictions recorded with it and \a full (fails closed).

    The restrictions for the creation of Programs that the current thread carries (its own record, and the
    restrictions of the code that started it or submitted the work that it runs) count for a record made on it
    whatever code makes it, also code without restrictions of its own, as they do for a Program that that code creates
    there: they are carried to the threads, work, objects and call references that it makes (qore#8023).

    Copies share the list of exemptions, so copying a record does not allocate (and cannot throw).
*/
struct QoreProgramCreationRecord {
    //! the restrictions, if \a set
    QoreParseOptions restrictions;
    //! every restriction that the record found, also those of the Programs that \a restrictions leaves out: counted
    //! when the record does not hold or was not made (then found by a walk that leaves nothing out), with the
    //! restrictions recorded with it; it includes \a restrictions (qore#8023)
    QoreParseOptions full;
    //! true if \a restrictions were recorded
    bool set = false;
    //! the restriction epoch (qore_restriction_epoch()) when the exemptions were last known to hold, if \a exempt
    int64 epoch = 0;
    //! the Programs whose restrictions \a restrictions leaves out, or nullptr if none
    std::shared_ptr<const QoreProgramCreationExemptionList> exempt;

    //! records the restrictions for the code that runs now if \a caller or \a lent_to has any, or if the current
    //! thread carries restrictions for the creation of Programs (qore_thread_carries_program_creation()), otherwise
    //! nothing
    /** Nothing is to be recorded without them: the restrictions of that code count then, and there are none
    */
    DLLLOCAL void record(const QoreParseOptions& caller, const QoreParseOptions& lent_to);

    //! returns true if the record was made and each of its exemptions still holds; fails closed (false if a Program
    //! is gone or its state cannot be resolved)
    DLLLOCAL bool holds() const;

    //! returns the restrictions that the creation of a Program counts for the record: \a restrictions if it holds,
    //! otherwise \a fallback, the restrictions recorded with it, and \a full
    DLLLOCAL QoreParseOptions get(const QoreParseOptions& fallback) const {
        return holds() ? restrictions : (fallback | full);
    }

    //! returns true if the record has restrictions: its own, or those of the Programs that it leaves out
    DLLLOCAL bool carries() const {
        return !!(full | restrictions);
    }

    //! returns a record of the restrictions of both records, each with the restrictions recorded with it if it was
    //! not made; it holds while both do
    /** @throw std::bad_alloc if the lists of exemptions cannot be merged
    */
    DLLLOCAL static QoreProgramCreationRecord merge(const QoreProgramCreationRecord& a,
            const QoreParseOptions& a_fallback, const QoreProgramCreationRecord& b,
            const QoreParseOptions& b_fallback);

    //! returns merge() of the records, or a record that was not made if they cannot be merged (std::bad_alloc): the
    //! restrictions recorded with both then count, with no exemption (fails closed); does not throw
    DLLLOCAL static QoreProgramCreationRecord mergeOrNone(const QoreProgramCreationRecord& a,
            const QoreParseOptions& a_fallback, const QoreProgramCreationRecord& b,
            const QoreParseOptions& b_fallback);

    DLLLOCAL bool operator==(const QoreProgramCreationRecord& other) const {
        if (set != other.set || full != other.full) {
            return false;
        }
        if (!set) {
            return true;
        }
        if (restrictions != other.restrictions) {
            return false;
        }
        if (exempt == other.exempt) {
            return true;
        }
        return exempt && other.exempt && *exempt == *other.exempt;
    }

    DLLLOCAL bool operator!=(const QoreProgramCreationRecord& other) const {
        return !(*this == other);
    }
};

//! Adds the functional-domain restrictions of the code that submitted work to those of the code that started the
//! thread while the work's references are released (qore#6844)
/** For a release that runs on a thread of other code (a drain or a cancellation by the code that calls it): the
    restrictions are added, not replaced, so that the release is never less restricted than the thread's own code
*/
class QoreSubmitterRestrictionsHelper {
public:
    DLLLOCAL explicit QoreSubmitterRestrictionsHelper(const QoreParseOptions& restrictions);
    //! also adds \a lent_to, the restrictions of the submitter that a lent object's method does not lend
    //! (QoreSandboxContext::lent_to_restrictions)
    DLLLOCAL QoreSubmitterRestrictionsHelper(const QoreParseOptions& restrictions, const QoreParseOptions& lent_to);
    DLLLOCAL ~QoreSubmitterRestrictionsHelper();

    DLLLOCAL QoreSubmitterRestrictionsHelper(const QoreSubmitterRestrictionsHelper&) = delete;
    DLLLOCAL QoreSubmitterRestrictionsHelper& operator=(const QoreSubmitterRestrictionsHelper&) = delete;

private:
    QoreParseOptions old_restrictions;
    QoreParseOptions old_lent_to;
    //! the restrictions for the creation of Programs in effect before (ThreadData::thread_program_creation)
    QoreProgramCreationRecord old_program_creation;
    uint64_t old_gen = 0;
    bool active = false;
};

//! Returns true if the initialization of library code, or the trusted build, that runs on the thread runs for sandboxed
//! code, which its barrier hides from qore_caller_is_sandboxed() (qore#9004)
DLLLOCAL bool qore_module_init_for_sandboxed_code();

//! Returns the ID of the sandboxed Program whose code requested the module load that runs on the thread, or 0
/** 0 also if the initialization of library code hides that code, and for trusted code that loads a module into a
    sandboxed Program: the load switched to that Program, but its code did not request the load (qore#9004)
*/
DLLLOCAL qore_program_id_t qore_module_load_requester_id();

//! Selects the barrier of a trusted build (see QoreModuleInitSandboxBarrierHelper)
struct QoreTrustedBuildTag {
    //! the Program that created the capability, whose code the build runs for (qore#6844)
    const QoreProgram* creator = nullptr;
};

//! Marks the creation of a module's own state on the thread while it exists (qore#7870)
/** What is created while it is the innermost mark, apart from what a method of a lent object that is called later
    creates, is the module's state, which every Program that requires the module reaches: it is not lent to the code
    that the loading code gives objects to, whether the module is library code or not (see
    qore_creation_by_lending_code()).  It needs no allocation: it saves the previous mark and restores it.
*/
class QoreModuleStateInitMarker {
public:
    DLLLOCAL QoreModuleStateInitMarker();
    DLLLOCAL ~QoreModuleStateInitMarker();

    QoreModuleStateInitMarker(const QoreModuleStateInitMarker&) = delete;
    QoreModuleStateInitMarker& operator=(const QoreModuleStateInitMarker&) = delete;

private:
    //! the thread whose mark this is, or nullptr
    ThreadData* td = nullptr;
    //! the mark that was the innermost before, restored by the destructor
    uint64_t prev_seq = 0;
};

class QoreModuleInitSandboxBarrierHelper {
public:
    //! Establishes the barrier for a module that is library code (\a active), or a lift for one that is not
    /** The barrier records whether the code that loads the library module is trusted, and its sandbox: while the
        module is initialized, that code is the caller of the loads that the initialization makes (see
        qore_caller_is_untrusted() and qore_caller_sandbox_ref()), so a module that is not library code that it loads
        is checked as a module that the code loads itself.  Such a module is initialized under a lift, which lets
        sandbox resolution see the code that loaded the library module again, so the module is governed by the
        sandbox of that code.

        A lift that cannot be recorded makes failed() return true: the load must then fail, since the module would
        be initialized as library code otherwise.

        In either case, the helper marks the module's load and initialization on the thread while it exists (see
        QoreModuleStateInitMarker, qore#7870)

        @param active true for library code
        @param library_dependency true for a dependency of a library AOT module loaded before that module's
        initialization (qore#6874): the library module's compiled code requires it, not the code that loads the library
        module, so no lift is pushed for it, and the library module's barrier hides that code from it as from the
        library module itself
    */
    DLLLOCAL QoreModuleInitSandboxBarrierHelper(bool active, bool library_dependency = false);

    //! The barrier of a trusted build (SandboxManager::createTrustedBuildCall()): its loader is trusted
    /** The code that runs under it is trusted library code built by trusted code, whoever called the capability: no
        sandbox of the code below the barrier is seen, and none is recorded as the loader's (the capability was created
        by code that no sandbox governed, and runs a fixed callback)

        @note anything that this barrier hides from the code below it must make qore_trusted_build_hides_nothing()
        false, which LazySharedValue and LazySharedMap use to skip it (qore#7684); keep the two in step
    */
    DLLLOCAL explicit QoreModuleInitSandboxBarrierHelper(const struct QoreTrustedBuildTag&);

    DLLLOCAL ~QoreModuleInitSandboxBarrierHelper();

    //! returns true if a module load could not record its permission boundary
    DLLLOCAL bool failed() const {
        return record_failed;
    }

    //! returns true if the helper recorded a barrier or a lift (it is restored when the helper is destroyed)
    DLLLOCAL bool recorded() const {
        return pushed;
    }

private:
    //! the mark of the module's load and initialization (and of a trusted build, whose barrier keeps what it creates
    //! from being lent already); a member, so that it is removed also if the constructor throws (qore#7870)
    QoreModuleStateInitMarker init_marker;
    bool pushed = false;
    bool record_failed = false;
    //! true if the barrier of library code could not be recorded for lack of memory (counted on the thread)
    bool unrecorded = false;
};

//! Marks module code that runs for no application: a module's init or del closure
/** The Program that loads or unloads a module does not call its init or del closure on its own behalf, so
    qore_reflection_has_module_caller() does not look beyond this point for an application Program; a call reflected
    from such code is judged by the strict comparison of its own Program with the target.
*/
class QoreModuleLifecycleBarrierHelper {
public:
    DLLLOCAL QoreModuleLifecycleBarrierHelper();
    DLLLOCAL ~QoreModuleLifecycleBarrierHelper();

private:
    bool pushed = false;
};

//! Keeps the requests and limits of the code that loads a module from the module's init closure (qore#10144)
/** The initialization of a module acts for the whole process: it runs once, and a module whose init closure raises an
    exception cannot be loaded again.  So nothing that concerns only the code that happens to load the module first may
    end the closure.  While the helper exists:
    - a cancellation of the thread, an interrupt of a sandbox and the wall and CPU time limits of the sandbox calls on
      the thread are deferred (see qore_push_cancel_deferral()): the first cancellation point after it raises them in
      the code that loads the module;
    - the memory that the thread allocates is charged to no sandbox call;
    - the thread's stack is limited as it was before the sandbox calls on the thread tightened the limit;
    - what the closure starts on other threads is not a part of the sandbox calls on the thread.

    Code of a restricted Program that the closure calls runs under its own sandbox's limits, also when that is the
    sandbox of the code that loads the module (see QoreSandboxBudgetStack::suspendLoader()), and never deferred (see
    ProgramThreadCountContextHelper).  Nothing bounds a closure that does not end, but the host's own means.

    The helper allocates nothing, so it cannot fail; prepare() must have succeeded before.
*/
class QoreModuleInitCallerLimitsHelper {
public:
    //! Checks before the closure starts that the limits of the loader can be kept from it
    /** A load whose own limits cannot be enforced fails here, where the module can still be loaded again
        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL static int prepare(ExceptionSink& xsink);

    //! @param active false for a module that code that is not trusted chose: it is governed by the sandbox of that
    //! code, and no other code can use it (see QoreAbstractModule::isTenantChosen())
    DLLLOCAL explicit QoreModuleInitCallerLimitsHelper(bool active);
    DLLLOCAL ~QoreModuleInitCallerLimitsHelper();

    QoreModuleInitCallerLimitsHelper(const QoreModuleInitCallerLimitsHelper&) = delete;
    QoreModuleInitCallerLimitsHelper& operator=(const QoreModuleInitCallerLimitsHelper&) = delete;

private:
    //! the thread whose limits are kept from the closure, or nullptr
    ThreadData* td;
    //! what ThreadData::noteBeforeSuspend() returned
    bool seen_before = false;
};

//! Resolves the manager for a POLICY check (filesystem/network); honors the policy barrier
/** Identical to @ref qore_find_thread_sandbox_manager_ref() except that an active policy
    barrier stops resolution at the Program context that was current when it was pushed, so
    trusted infrastructure code does not inherit a sandboxed caller's filesystem/network policy.
    The managers of Programs entered inside the barrier still win, so a callback re-entering
    sandboxed code, and the module code it calls, remains sandboxed.

    The confinements of the calls on the thread (SandboxManager::callWithFilesystemRoot(), qore#7821) are combined with
    the result; the policy of the code fails closed before they are (qore_sandbox_policy_fail_closed(), issue #6942),
    as a confinement restricts only the file system.  A result of nullptr for the code of a Program that a policy
    governs fails closed in QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy).

    @since Qore 3.0
*/
DLLLOCAL QoreSandboxManager* qore_find_thread_sandbox_policy_manager_ref();

//! returns true if a file system and network policy must govern the code of the Program: it has a sandbox manager of
//! its own, or the policy manager of the code that created it (issues #6913, #6942)
DLLLOCAL bool qore_program_has_policy_sandbox(QoreProgram* pgm);

//! returns the current Program of the thread, or nullptr, also on a thread without thread data (a native thread)
DLLLOCAL QoreProgram* qore_thread_current_program_if_any();

#ifdef DEBUG
//! makes the policy lookups of the thread find no policy (debug hooks, issues #6913, #6942); returns the old value
DLLLOCAL bool qore_sandbox_dbg_set_drop_policy(bool drop);
#endif

//! returns the Program of the code that calls the library: the nearest Program on the call stack that is not a
//! module's (the code of a module acts for its caller), or nullptr if there is none
DLLLOCAL QoreProgram* qore_get_calling_program();

//! returns the Program of the code that calls the library as qore_get_calling_program() does, except that for the code
//! of a host Program called for a borrower restricted from external information (see QoreLentProgramInfoHelper), the
//! borrower's Program: for the information of the host that the calling code may receive (qore#7678)
DLLLOCAL QoreProgram* qore_get_information_calling_program();

//! returns true if the code that calls the library runs in a host Program called for a borrower restricted from
//! external information (see QoreLentProgramInfoHelper; qore#7678): it may use no function of the external-information
//! domain
DLLLOCAL bool qore_lent_program_refuses_external_info();

//! returns true if the code of a host Program called for a borrower restricted from external information makes the
//! call itself (not module code that it calls): the functions of the external-information domain are refused to it
//! at run time (qore#7678)
DLLLOCAL bool qore_lent_program_refuses_external_info_builtin();

//! returns true if the code of a host Program called for a borrower restricted from external information makes the
//! call itself (not module code that it calls) and a borrower of a lent call on the thread's stack does not allow the
//! debugger, or is not known: the functions of the DEBUGGER domain are refused to it at run time, as they are to the
//! borrower (qore#8782)
DLLLOCAL bool qore_lent_program_refuses_debugger_builtin();

//! returns true if a lent Program call record applies to the calling code (see qore_lent_call_record_applies()),
//! setting \a positive to the intersection of QoreParseOptions::POSITIVE_OPTIONS across every borrower in the active
//! lent-call chain, or to empty if any borrower is unknown or a lent record could not be pushed (fails closed;
//! qore#9559)
/** A debugger-only record (QoreLentProgramRecord::debugger_only) applies too; where the chain lacks the DEBUGGER domain
    (a debugger-only record, or a record of a borrower restricted from external information, whose borrower does not
    hold it or that was carried from such a chain, or a thread carried from one), \c PO_ALLOW_DEBUGGER and
    \c PO_NO_CHILD_PO_RESTRICTIONS are removed, and \a lacks_debugger is set; \a info is set to true if a record of a
    borrower restricted from external information (or one that could not be pushed) applies, false if only
    debugger-only records do, so that the Program created takes PO_NO_EXTERNAL_INFO only then; \a full_lock is set to
    false if every record is a debugger-only record: the Program created is then not locked, but cannot get the
    options that make it hold the DEBUGGER domain (qore_program_private_base::po_debugger_locked; qore#8782)
*/
DLLLOCAL bool qore_lent_call_positive_options(QoreParseOptions& positive, bool& info, bool& full_lock,
        bool& lacks_debugger);

//! returns true if the code of the current Program runs for an object or a call reference of sandboxed code restricted
//! from external information (a provenance frame applied since the thread's latest switch between Programs; module
//! code runs with the restrictions of a sandboxed caller only), and the calling code is restricted from it (see
//! qore_caller_restricts_domain()): code of a library module that runs, on a thread that the restricted code did not
//! start, the closure or the method of an object created for that code (qore#9153)
DLLLOCAL bool qore_provenance_restricts_external_info();

class ThreadData;

//! Records a call into a host Program for code restricted from external information, for the duration of the call
/** Used by the methods of a Program object that run the Program's code (Program::callFunction(), ...) and by the call
    references and expressions that a Program object gives, before they switch to the Program: if the calling code
    may not read external information, the target is not restricted from it itself, and the target is not the calling
    code's Program, the target's code (and the module code that it calls) answers the requests of information of the
    host as the borrower would: qore_caller_may_read_external_info(), runtime_no_external_info(),
    qore_get_information_calling_program(), and the functions of the external-information domain are refused at run
    time (qore#7678).  Every other check is unchanged.  Fails closed: if the record cannot be made, an exception is
    raised and the caller must not make the call
*/
//! true once any Program had a restriction (see SyncParseOptions.h)
DLLLOCAL extern std::atomic<bool> qore_program_restrictions_seen;
//! true once any Program had options with PO_NO_EXTERNAL_INFO (see SyncParseOptions.h; qore#7507)
DLLLOCAL extern std::atomic<bool> qore_no_external_info_used;
//! true once any Program may not hold the DEBUGGER domain (see SyncParseOptions.h; qore#8782)
DLLLOCAL extern std::atomic<bool> qore_program_debugger_lack_seen;

//! returns true if a lent Program call may need a record: once a Program ever had a restriction of a functional domain
//! or may not hold the DEBUGGER domain (qore#8782)
DLLLOCAL inline bool qore_lent_records_possible() {
    return qore_program_restrictions_seen.load(std::memory_order_relaxed)
        || qore_program_debugger_lack_seen.load(std::memory_order_relaxed);
}

//! returns true if a call of a method of a lent object that enters the Program of the method's code from the given
//! Program on the current thread can make the context that it enters a grant (qore#7052, qore#5719)
/** The test of the calling code that ProgramThreadCountContextHelper::set() makes before it marks the capability,
    for the fast method paths, which make it before they enter the Program (see
    qore_object_private::fastMethodCallMayEnterCapability()); called only for an object with
    qore_object_private::capability_origin in a process where a Program had a restriction
*/
DLLLOCAL bool qore_lent_method_fast_call_needs_frame(const QoreProgram* caller_pgm);

//! the record of a call into a host Program that a Program object lent to code restricted from external information
//! names (qore#7678; ThreadData::lent_program_info), or to code that does not hold the DEBUGGER domain (a
//! debugger-only record, qore#8782)
struct QoreLentProgramRecord {
    //! the host Program called
    const QoreProgram* target;
    //! the Program of the code that called it (see qore_get_information_calling_program())
    const QoreProgram* borrower;
    //! true for a debugger-only record: the borrower may read external information, but does not hold the DEBUGGER
    //! domain, and the host Program allows the debugger (qore#8782)
    /** Only the DEBUGGER checks of a lent call read it (qore_lent_program_refuses_debugger_builtin(),
        qore_lent_call_check_debugger_class(), qore_lent_call_positive_options()), and, for a sandboxed borrower
        (\a sandboxed_borrower), the operations that give the code, the data or the control of a Program
        (qore_lent_call_check_program_control()), which are then refused to the code of the call, module code
        included, as the same module called by the sandboxed borrower directly is refused them by name (qore#9624);
        the code of the call answers the requests of information, the imports and the grants as the host Program, as
        without a record, and so do the ProgramControl operations for a borrower that is not sandboxed, which may
        call the module that makes them directly as well
    */
    bool debugger_only = false;
    //! true for a record carried from a chain of lent calls with a borrower that does not hold the DEBUGGER domain
    //! (or none is known), which the record's own borrower need not show (qore#8782)
    /** Set where the record is carried to other work (a thread, a call reference, an asynchronous step; see
        qore_lent_capture_lacks_debugger()), as only the innermost record is carried: the DEBUGGER checks of the call
        count the record as one of a borrower that does not hold the domain (qore_lent_record_lacks_debugger()); the
        other readers ignore it
    */
    bool lacks_debugger = false;
    //! true if the record's borrower is sandboxed, or the record is a part of a chain of lent calls, or was carried
    //! from one, with a record whose borrower is (qore#9624)
    /** Decided when the record is made, while the borrower is alive (see qore_lent_new_record_sandboxed()): a record
        carried to other work (a thread, a call reference, an asynchronous step) keeps it without reading the borrower;
        a nested record inherits it from the records of the thread.  With a debugger-only record that applies to the
        calling code, qore_lent_call_check_program_control() refuses the operations that give the code, the data or
        the control of a Program; a record of a borrower restricted from external information refuses them anyway
    */
    bool sandboxed_borrower = false;
};

//! hides the lent Program calls of the thread from the code that runs while it exists (qore#8782)
/** For the callbacks of a debugger (qore_debug_program_private), which the code of a lent call can trigger on its
    thread (a step, a breakpoint, a function entry): the debugger's code is not a part of the call, but acts for the
    code that holds the debugger (a borrower that does not allow the debugger can make none in the call, see
    qore_lent_call_check_debugger_class()); without it, the operations of the debugger that a
    lent call refuses (qore_lent_call_check_program_control()) would fail in its callbacks, as would the DEBUGGER domain
    of the code of the Program of the call.  The records are restored when it is destroyed; the lent calls that the
    code makes meanwhile have their own records.  Nothing is allocated: it cannot fail.  In the debugger callbacks it is
    declared after the reference to the debugger (qore_debug_program_private::CallbackGuard), so the records are restored
    before that reference is released: if the release is the last one, the destructor of the debugger's class runs in
    the context of the lent call, which refuses no destructor
*/
class QoreLentCallMaskHelper {
public:
    DLLLOCAL QoreLentCallMaskHelper();
    DLLLOCAL ~QoreLentCallMaskHelper();

    QoreLentCallMaskHelper(const QoreLentCallMaskHelper&) = delete;
    QoreLentCallMaskHelper& operator=(const QoreLentCallMaskHelper&) = delete;

private:
    ThreadData* td = nullptr;
    //! the records of the thread's lent calls while they are hidden
    std::vector<QoreLentProgramRecord> saved;
    unsigned saved_failed = 0;
    const void* saved_applied_ref = nullptr;
    bool saved_lacks_debugger = false;
};

//! Records a call into the host Program \a target for a caller restricted from external information (qore#7678), or
//! a debugger-only record for a caller that does not hold the DEBUGGER domain (qore#8782)
/** Decided in the context of the calling code, before the call switches to \a target; see QoreLentProgramInfoHelper.
    The record is removed with ThreadData::lent_program_info.pop_back() when the call ends

    @param dedupe true if a record that names the same target and the same borrower is already the innermost one (the
    Program API made it before the call entered the Program's context): none is pushed; a record of another borrower
    is not the same, as the caller that re-enters the Program is another one (qore#8703)

    @return 1 if a record was pushed, 0 if none was needed, -1 if it could not be made (an exception was raised in
    \a xsink and the call must not be made)
*/
DLLLOCAL int qore_push_lent_program_record(ThreadData* t, QoreProgram* target, ExceptionSink* xsink,
        bool dedupe = false);

//! true while a system-policy capability runs on the thread (see QoreCapabilityReliefHelper)
DLLLOCAL bool qore_capability_active();

//! returns the restriction classes that a capability declared for the code of \a code_pgm that runs now (qore#8624)
/** Non-zero only inside a capability with a declared relief (SandboxManager::createSystemPolicyCall() with the
    domains), for code of the Program that created it that runs directly in it
*/
DLLLOCAL int64 qore_capability_relief(const QoreProgram* code_pgm);

//! records that a capability relieves the code of \a pgm of the restriction classes \a classes while it runs
class QoreCapabilityReliefHelper {
public:
    DLLLOCAL QoreCapabilityReliefHelper(const QoreProgram* pgm, int64 classes, ExceptionSink* xsink) {
        // every capability has a frame: the one of a capability without a relief records that the call is made in one
        init(pgm, classes, xsink);
    }

    DLLLOCAL ~QoreCapabilityReliefHelper() {
        if (td) {
            pop();
        }
    }

    QoreCapabilityReliefHelper(const QoreCapabilityReliefHelper&) = delete;
    QoreCapabilityReliefHelper& operator=(const QoreCapabilityReliefHelper&) = delete;

private:
    ThreadData* td = nullptr;

    DLLLOCAL void init(const QoreProgram* pgm, int64 classes, ExceptionSink* xsink);
    DLLLOCAL void pop();
};

DLLLOCAL bool qore_program_is_sandboxed(const QoreProgram* pgm);

//! Records who makes a call that enters a Program without user code of the Program (qore#9790)
/** A builtin that runs in a sandboxed Program, such as set_global_var_value(), changes that Program, and the Program
    that it runs in does not tell whose change it is: the Program's own code can call it, and so can other code through
    the Program object (Program::callFunction() with its name, a call reference that the Program gave, an expression).
    The code that enters the Program so is judged here, before the call switches to the Program; for the top-level code,
    which has no frame of its own, the record says that the Program's own code runs.  See
    qore_program_own_or_host_call().

    The object is linked in the thread's data until it is destroyed; nothing is allocated.
*/
class QoreProgramEntryRecordHelper {
public:
    //! \a target: the Program entered, or nullptr to record nothing; \a own_code: true if its own code runs next
    DLLLOCAL QoreProgramEntryRecordHelper(const QoreProgram* target, bool own_code = false) {
        // a Program that is not sandboxed is no handle, and its code is not governed as such
        if (target && qore_program_is_sandboxed(target)) {
            init(target, own_code);
        }
    }

    DLLLOCAL ~QoreProgramEntryRecordHelper() {
        if (td) {
            pop();
        }
    }

    QoreProgramEntryRecordHelper(const QoreProgramEntryRecordHelper&) = delete;
    QoreProgramEntryRecordHelper& operator=(const QoreProgramEntryRecordHelper&) = delete;

private:
    friend bool qore_program_own_or_host_call(const QoreProgram* p);
    friend const QoreProgram* qore_program_change_caller(const QoreProgram* p);

    ThreadData* td = nullptr;
    const QoreProgramEntryRecordHelper* prev = nullptr;
    //! the Program entered
    const QoreProgram* pgm = nullptr;
    //! the Program of the code that entered it, which is on the thread's stack while this object exists
    const QoreProgram* caller = nullptr;
    //! the innermost frame of the thread when the Program was entered
    const QoreStackLocation* frame = nullptr;
    //! true if the Program's own code, or code that no sandbox governs, made the call
    bool allowed = false;

    DLLLOCAL void init(const QoreProgram* target, bool own_code);
    DLLLOCAL void pop();
};

//! Returns true if the code of \a p itself, or code that no sandbox governs, made the builtin call that runs (qore#9790)
/** The call was made by the code of \a p if qore_get_builtin_call_site_program() says so; the run of builtin calls that
    ends in a QoreProgramEntryRecordHelper of \a p has the caller that it recorded.  Called where no builtin frame is
    the innermost one, it says whether the code of \a p runs.  False if the calling code is not known (fails closed): a
    constant initializer in code that is parsed into the Program, for example
*/
DLLLOCAL bool qore_program_own_or_host_call(const QoreProgram* p);

//! Returns true if code of a Program without a sandbox or restrictions, or of a library module, made the builtin call
//! that runs, whoever called that code (qore#9790)
/** The code that makes the call is judged, not the code that it acts for: host code that a sandboxed Program called makes
    its own decision.  False for a call through a reference to the builtin that such a Program created and gave to
    host code, and if the calling code is not known (fails closed; see qore_get_builtin_call_site_program())
*/
DLLLOCAL bool qore_unrestricted_code_makes_call();

//! Returns the Program of the code that changes \a p now, to name it in an error, or nullptr if it is not known
/** The Program that the running builtin records, or, if that is \a p itself, the one that entered \a p (see
    QoreProgramEntryRecordHelper)
*/
DLLLOCAL const QoreProgram* qore_program_change_caller(const QoreProgram* p);

class QoreLentProgramInfoHelper {
public:
    DLLLOCAL QoreLentProgramInfoHelper(QoreProgram* target, ExceptionSink* xsink) {
        // in a process where no Program ever had a restriction or may lack the DEBUGGER domain, no call needs a record
        // (qore_lent_records_possible(); qore#8782)
        if (target && qore_lent_records_possible()) {
            init(target, xsink);
        }
    }

    DLLLOCAL ~QoreLentProgramInfoHelper() {
        if (td) {
            pop();
        }
    }

    QoreLentProgramInfoHelper(const QoreLentProgramInfoHelper&) = delete;
    QoreLentProgramInfoHelper& operator=(const QoreLentProgramInfoHelper&) = delete;

private:
    ThreadData* td = nullptr;
    const QoreProgram* tgt = nullptr;

    //! records the call if the calling code may not read external information (see the class)
    DLLLOCAL void init(QoreProgram* target, ExceptionSink* xsink);
    //! removes the record
    DLLLOCAL void pop();
};

//! returns true if the code that calls the library runs in a lent Program call (see QoreLentProgramInfoHelper), with
//! the borrower of the call (nullptr if none is known) in \a borrower (qore#8690)
DLLLOCAL bool qore_lent_program_call_borrower(const QoreProgram*& borrower);

//! returns -1 with an exception raised if an object of \a cls may not be made by name in a lent Program call
//! (create_object()): its methods would run the code of a Program that answers for the host outside of the call
//! (qore#8690); 0 if it may
DLLLOCAL int qore_lent_call_check_object_by_name(const QoreClass& cls, ExceptionSink* xsink);

//! returns -1 with an exception (\a err) raised if the calling code may not import the \a kind \a name from
//! \a source into another Program: \a source is the target of the lent Program call that the calling code runs in
//! (qore#8782); 0 if it may
/** An import from a Program is a grant of the Program that makes it: what it imports answers for \a source also in a
    lent call.  In a lent call of \a source, its code acts for the borrower, so an import made then, by a method of
    the Program object that runs a builtin in \a source or by the code of \a source, would give the borrower the code
    or the data of \a source outside of the call; it is refused (fails closed), also while a record could not be
    pushed.  The import of module code, which acts for its caller, and of a Program that is not the call's target
    are not affected.
*/
DLLLOCAL int qore_lent_call_check_import(const QoreProgram* source, const char* err, const char* kind,
        const char* name, ExceptionSink* xsink);

//! returns -1 with PROGRAM-ERROR raised if the calling code may not create a child of \a parent: \a parent is the
//! target of the lent Program call that the calling code runs in (qore#8782); 0 if it may
/** A child inherits the code and the data of its parent: its public functions, classes, global variables, constants
    and hashdecls, and, whatever the child's options (also with PO_NO_USER_API), the typedefs and enums of its root
    namespace, which can name a class that is not public; they answer for \a parent in the child as an import would
    (see qore_lent_call_check_import()), so a child made in a lent call of \a parent is refused, also while a record
    could not be pushed (fails closed).  An independent Program, which has no parent, is not affected.
*/
DLLLOCAL int qore_lent_call_check_child_program(const QoreProgram* parent, ExceptionSink* xsink);

//! raises a \c PROGRAM-ERROR exception and returns -1 if the calling code runs in a lent Program call, or in one whose
//! record could not be pushed, for the method or function \a method (a method with its class:
//! \c "ProgramControl::getGlobalVars"), which gives the code, the data or the control of a Program (any Program, not
//! only the Program of the call), or in a lent Program call with a debugger-only record of a sandboxed borrower, or
//! of a chain with one (QoreLentProgramRecord::sandboxed_borrower), which the code of the call, module code included,
//! is refused, as the sandboxed borrower that calls the module directly is by name (qore#9624); returns 0
//! otherwise, also in a call with debugger-only records of borrowers that are not sandboxed only (qore#8782)
DLLLOCAL int qore_lent_call_check_program_control(const char* method, ExceptionSink* xsink);

//! raises an \c INVALID-FUNCTION-ACCESS exception and returns -1 if an object of \a cls, a class of the DEBUGGER
//! domain (also by a base class), is created by code that runs in a lent Program call (also module code), or in one
//! whose record could not be pushed, unless every borrower of the lent calls on the thread's stack holds the DEBUGGER
//! domain; also in a call with a debugger-only record; returns 0 otherwise (qore#8782)
/** The object outlives the call: a debugger made in the call, such as a subclass of DebugProgram of a module, whose
    builtin base constructor runs as module code, would give the borrower the debugger of the Program of the call.

    Called by the constructors of the builtin classes of the DEBUGGER domain that can be instantiated
    (DebugProgram::constructor(), Breakpoint::constructor()), which every object of a class of the domain runs: a
    module cannot declare the domain, and the constructor of ProgramControl always raises an exception; a builtin
    class added to the domain must call it in its constructor too.  Not in the construction of every object, which
    would cost a test in each
*/
DLLLOCAL int qore_lent_call_check_debugger_class(const QoreClass& cls, ExceptionSink* xsink);

//! The record of a lent Program call (see QoreLentProgramInfoHelper) that a call reference carries (qore#8690)
/** A call reference that a builtin makes from a name in a lent call of the Program that it resolves the name in
    (get_call_reference() called through Program::callFunction(), for example), or that a Program object gives to
    restricted code (Program::getCallReference()), carries the record of that lent call: each of its calls is made as
    part of it (QoreCarriedLentCallHelper), wherever, whenever and by whatever code it is made.  A dependency reference
    is held to each Program of the record.
*/
class QoreCarriedLentCall {
public:
    DLLLOCAL QoreCarriedLentCall() = default;

    DLLLOCAL ~QoreCarriedLentCall() {
        clear();
    }

    QoreCarriedLentCall(const QoreCarriedLentCall&) = delete;
    QoreCarriedLentCall& operator=(const QoreCarriedLentCall&) = delete;

    //! returns true if a record is carried
    DLLLOCAL explicit operator bool() const {
        return set;
    }

    //! returns the host Program called, or nullptr for a record that could not be pushed (fails closed)
    DLLLOCAL const QoreProgram* getTarget() const {
        return target;
    }

    //! returns the borrower's Program, or nullptr if none is known
    DLLLOCAL const QoreProgram* getBorrower() const {
        return borrower;
    }

    //! returns true if the record is one of a lent Program call for the borrower \a pgm restricted from external
    //! information (not a debugger-only record, which does not change what the call answers)
    DLLLOCAL bool isForBorrower(const QoreProgram* pgm) const {
        return set && target && !debugger_only && borrower == pgm;
    }

    //! returns true if the record is a debugger-only record (see QoreLentProgramRecord::debugger_only; qore#8782)
    DLLLOCAL bool isDebuggerOnly() const {
        return debugger_only;
    }

    //! returns true if the record is carried from a chain with a borrower that does not hold the DEBUGGER domain (see
    //! QoreLentProgramRecord::lacks_debugger; qore#8782)
    DLLLOCAL bool lacksDebugger() const {
        return lacks_debugger;
    }

    //! takes the record of the lent Program call that the code that calls the library runs in, if any
    /** @return true if a record was taken
    */
    DLLLOCAL bool captureInCall();

    //! takes the record that a lent call of \a target from the calling code would make (see
    //! QoreLentProgramInfoHelper), decided now, in the calling code's context
    /** @return true if a record was taken
    */
    DLLLOCAL bool captureFor(QoreProgram* target);

    //! takes the record of \a other, with references of its own
    DLLLOCAL void assign(const QoreCarriedLentCall& other);

    //! releases the record
    DLLLOCAL void clear();

private:
    //! the host Program called, or nullptr for a record that could not be pushed (fails closed: the calls answer as
    //! for a borrower that is not known)
    const QoreProgram* target = nullptr;
    //! the borrower's Program, or nullptr if none is known
    const QoreProgram* borrower = nullptr;
    //! true if a record is carried
    bool set = false;
    //! true for a debugger-only record (see QoreLentProgramRecord::debugger_only; qore#8782)
    bool debugger_only = false;
    //! true for a record carried from a chain with a borrower that does not hold the DEBUGGER domain (see
    //! QoreLentProgramRecord::lacks_debugger; qore#8782)
    bool lacks_debugger = false;
    //! true for a record of a sandboxed borrower or carried from a chain with one (see
    //! QoreLentProgramRecord::sandboxed_borrower; qore#9624)
    bool sandboxed_borrower = false;

    //! sets the record, with dependency references to its Programs
    DLLLOCAL void setRecord(const QoreProgram* t, const QoreProgram* b, bool dbg_only, bool lacks_dbg,
            bool sandboxed);

    friend class QoreCarriedLentCallHelper;
};

//! returns true if the record of the lent Program call that \a ref carries is applied on the thread by the runtime's
//! fast call through it (QoreCarriedLentCallHelper with \a ref; qore#8690)
DLLLOCAL bool qore_carried_lent_call_applied(ThreadData* td, const void* ref);

//! returns the first class of the hierarchy of \a cls whose methods answer for the host in the lent Program call of
//! the record \a rec, nullptr if none does (a builtin or a module's class, or one of the borrower's own; qore#8690)
/** A record that could not be made answers as for a borrower that is not known (fails closed): \a cls is returned
*/
DLLLOCAL const QoreClass* qore_lent_call_host_class(const QoreClass& cls, const QoreCarriedLentCall& rec);

//! Makes a call of a call reference as part of the lent Program call whose record it carries (qore#8690)
/** Pushes the record for the duration of the call; a record that cannot be pushed (out of memory) is counted as one
    that could not be pushed: the call answers as for a borrower that is not known (fails closed)
*/
class QoreCarriedLentCallHelper {
public:
    //! pushes the record of \a rec, if any; \a ref, if given, is the reference that carries it, whose fast call
    //! the runtime makes with the record applied (see qore_carried_lent_call_applied())
    DLLLOCAL QoreCarriedLentCallHelper(const QoreCarriedLentCall& rec, const void* ref = nullptr) {
        if (rec) {
            push(rec, ref);
        }
    }

    DLLLOCAL ~QoreCarriedLentCallHelper() {
        if (td) {
            pop();
        }
    }

    //! ends the mark of the reference as applied, keeping the record: only the admission of the fast call through
    //! the reference needs it, and a call of the same reference in the callee must push the record again
    DLLLOCAL void endApplied();

    QoreCarriedLentCallHelper(const QoreCarriedLentCallHelper&) = delete;
    QoreCarriedLentCallHelper& operator=(const QoreCarriedLentCallHelper&) = delete;

private:
    ThreadData* td = nullptr;
    const QoreProgram* tgt = nullptr;
    //! the reference that was applied before, if \c applied_ref
    const void* old_applied_ref = nullptr;
    bool pushed = false;
    //! true if the helper marked the reference whose record it pushed as applied
    bool applied_ref = false;

    DLLLOCAL void push(const QoreCarriedLentCall& rec, const void* ref);
    DLLLOCAL void pop();
};

//! returns the temporary directory of the Program of the code that calls the library (see qore_get_calling_program()
//! and Program::setTempDir()) as a new string, or nullptr if it has none (qore#7656)
DLLLOCAL QoreStringNode* qore_get_caller_temp_dir();

//! Returns true if every sandbox that governs the current thread's code allows uncontrolled APIs, or if none does
/** Visits the managers that qore_find_thread_sandbox_policy_manager_ref() (\a policy true) or
    qore_find_thread_sandbox_manager_ref() (\a policy false) would combine, with the same resolution rules, without
    combining them: it allocates nothing and returns as soon as one of them refuses uncontrolled APIs.  It runs on
    every call of an uncontrolled API by code that a sandbox governs (qore#5741).

    @param policy resolve the policy managers (true) or the governing ones (false)
    @param found if not nullptr, set to true if any manager was visited, so that the caller can tell a policy that
    allows uncontrolled APIs from one that cannot be resolved (issue #6942)
    @param past_trusting true (the default) to resolve the restriction of the code: a trusted manager of a Program
    does not end the walk, so code that it governs and that runs for restricted code is refused them (qore#8947);
    false for the sandbox of the calling code alone, where the first Program with a manager of its own that governs
    alone ends the walk (the caller-judged APIs; see check_sandbox_restricted_builtin())

    @since Qore 3.0
*/
DLLLOCAL bool qore_thread_sandbox_allows_uncontrolled_apis(bool policy, bool* found = nullptr,
        bool past_trusting = true);
//! returns true if every sandbox that governs the code of the thread allows raw datasources in its setting (qore#8320),
//! or if the code may use uncontrolled APIs with no restriction class restricted by its sandboxes
//! (qore_thread_sandbox_uncontrolled_api_state()) or by its parse options and those of the code that it acts for
//! (qore_get_caller_restricted_domains()) (qore#7832); see qore_thread_sandbox_allows_uncontrolled_apis()
DLLLOCAL bool qore_thread_sandbox_allows_raw_datasources(bool policy, bool* found = nullptr);
//! returns true if every sandbox that governs the code that runs on the current thread allows raw SQL (qore#9135)
DLLLOCAL bool qore_thread_sandbox_allows_raw_sql();

//! Applies the fail-closed rule of the policy lookup to \a sm, a policy manager (referenced) that a walk resolved
/** Returns \a sm if it is set; otherwise, for the code of a Program that a policy governs (not during library
    initialization), the policy of the code that a new walk resolves (a manager set since the first walk), or a
    manager that denies every access if it resolves none, and nullptr for any other code (issues #6913, #6942); used
    where the policy is resolved without QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy) (a capture of the
    sandbox, the creator policy of a new Program, the policy recorded by a datasource setter)

    @return a referenced manager, or nullptr
*/
DLLLOCAL QoreSandboxManager* qore_sandbox_policy_fail_closed(QoreSandboxManager* sm);

//! Returns the policy manager of the code (referenced), without the confinements of the thread, or nullptr
/** The walk of qore_find_thread_sandbox_policy_manager_ref() before the confinements of the calls on the thread
    (SandboxManager::callWithFilesystemRoot()) are combined with its result
*/
DLLLOCAL QoreSandboxManager* qore_find_thread_sandbox_base_policy_manager_ref();

//! Returns the manager (referenced) whose raw datasource policy applies to the code, or nullptr (qore#8320, qore#7832)
/** \a policy (referenced again) if the thread has no confinement of a call (SandboxManager::callWithFilesystemRoot()),
    otherwise the policy of the code without the confinements, failing closed as the policy does: the file rules of a
    confinement are not a restriction class for raw datasources (QoreSandboxManager::getRawDatasourcePolicy()), as the
    code inside it may still use uncontrolled APIs.  Returns nullptr if no policy governs the code (with or without a
    confinement), or if the lookup cannot allocate; the caller then applies the decision of the walk
    (qore_thread_sandbox_allows_raw_datasources()), which leaves out the confinements too

    @param policy the policy manager of the code (qore_find_thread_sandbox_policy_manager_ref()), or nullptr
*/
DLLLOCAL QoreSandboxManager* qore_find_thread_sandbox_raw_policy_manager_ref(QoreSandboxManager* policy) noexcept;

#ifdef DEBUG
//! Returns \a sm, or nullptr with its reference released while a debug hook drops the policy of the thread
/** (dbg_sandbox_drop_policy(), issues #6913, #6942)
*/
DLLLOCAL QoreSandboxManager* qore_sandbox_dbg_filter_policy(QoreSandboxManager* sm);

//! Makes the policy managers of \a pgm look as if they could not be referenced on the thread; returns the old Program
/** (dbg_sandbox_unresolve_program(), issue #8133); nullptr ends it
*/
DLLLOCAL const QoreProgram* qore_sandbox_dbg_set_unresolved_program(const QoreProgram* pgm);
#endif

//! Returns true if \a sm, or a composition that it is a member of, governs the code running on the current thread
/** The governing sandboxes are resolved as for QoreSandboxManagerHelper::All (see qore_caller_tenant_isolated());
    used to refuse a change that lifts a restriction of a manager to the code that it governs
*/
DLLLOCAL bool qore_thread_sandbox_governed_by(const QoreSandboxManager* sm);

//! Pushes a sandbox policy barrier on the current thread; returns 0 for OK, -1 for no thread data
DLLLOCAL int qore_push_sandbox_policy_barrier();

//! Pushes a file-system confinement on the current thread (SandboxManager::callWithFilesystemRoot(), qore#7821)
/** Every policy check on the thread (qore_find_thread_sandbox_policy_manager_ref()) is also checked against \a sm until
    the confinement is popped, except under a policy barrier, a system-policy capability or a module initialization
    barrier established after it was pushed; the work of other threads, including the threads and operations that the
    code starts, is not confined.  \a sm is referenced while it is pushed.

    @return 0 for OK, -1 for no thread data or no memory (nothing is pushed)
*/
DLLLOCAL int qore_push_fs_confinement(QoreSandboxManager* sm);

//! Pops the innermost file-system confinement pushed with qore_push_fs_confinement()
DLLLOCAL void qore_pop_fs_confinement();

//! Keeps the file-system and network policy of the caller of a trusted build in the build (qore#9806)
/** The policy is resolved when the helper is created, before the barrier of the build hides the caller, and applies
    from establish() on, as a confinement does (see qore_push_fs_confinement()): it is combined with the policy of the
    build's own code, and not applied under a barrier established in the build.  Objects that capture the policy when
    they are created, such as a connect operation, keep it.
*/
class QoreBuildPolicyHelper {
public:
    //! Resolves the policy that applies to the calling code
    /** @param kept another policy that applies in the build, or nullptr; the policy that a capability keeps (see
        qore_get_kept_build_policy_ref()), which must exist as long as this object
    */
    DLLLOCAL explicit QoreBuildPolicyHelper(QoreSandboxManager* kept);
    //! Ends the policy, if it was established
    DLLLOCAL ~QoreBuildPolicyHelper();
    QoreBuildPolicyHelper(const QoreBuildPolicyHelper&) = delete;
    QoreBuildPolicyHelper& operator=(const QoreBuildPolicyHelper&) = delete;

    //! Applies the policies, if there are any; called once the barrier of the build is recorded
    /** @return 0 for OK, -1 if a policy could not be recorded
    */
    DLLLOCAL int establish();

private:
    //! the policy, referenced, or nullptr if none applies to the caller
    QoreSandboxManager* policy;
    //! the policy that the capability keeps, or nullptr
    QoreSandboxManager* const kept;
    //! the number of policies that were recorded
    unsigned pushed = 0;
};

//! Returns the policy that a trusted build capability with the policy of its callers keeps from its creation
/** @return the policy (referenced) if the code that creates the capability runs in a call with a policy of its own, such
    as a trusted build with the policy of its caller, or nullptr: the policy of a Program applies in the build as long
    as the Program has it
*/
DLLLOCAL QoreSandboxManager* qore_get_kept_build_policy_ref();

//! Counts a piece of work that the module cleanup has handed over and that has not ended yet (qore#6928)
/** See QoreModuleCleanupWorkFlag and qore_module_cleanup_drain_work()
*/
DLLLOCAL void qore_module_cleanup_work_begin();

//! Ends a piece of work counted with qore_module_cleanup_work_begin()
DLLLOCAL void qore_module_cleanup_work_end();

//! A flag that marks work that the module cleanup hands over to the asynchronous I/O controller, and counts it
/** Set, the flag counts the work it belongs to until it is cleared or destroyed (qore_module_cleanup_work_begin(),
    qore_module_cleanup_work_end()): the module cleanup waits for that work to end before it waits for the threads of
    the next module Program and deletes it (qore_module_cleanup_drain_work()), as a canceled operation's onComplete()
    and the release of its references enter the Program of the operation's class (qore#6928).  A copy counts the work
    again, a move transfers it; a flag that is not set costs nothing.
*/
class QoreModuleCleanupWorkFlag {
public:
    DLLLOCAL QoreModuleCleanupWorkFlag() = default;

    DLLLOCAL QoreModuleCleanupWorkFlag(bool work) : work(work) {
        if (work) {
            qore_module_cleanup_work_begin();
        }
    }

    DLLLOCAL QoreModuleCleanupWorkFlag(const QoreModuleCleanupWorkFlag& old) : QoreModuleCleanupWorkFlag(old.work) {
    }

    DLLLOCAL QoreModuleCleanupWorkFlag(QoreModuleCleanupWorkFlag&& old) noexcept : work(old.work) {
        old.work = false;
    }

    DLLLOCAL ~QoreModuleCleanupWorkFlag() {
        if (work) {
            qore_module_cleanup_work_end();
        }
    }

    DLLLOCAL QoreModuleCleanupWorkFlag& operator=(bool new_work) {
        if (new_work != work) {
            if (new_work) {
                qore_module_cleanup_work_begin();
            } else {
                qore_module_cleanup_work_end();
            }
            work = new_work;
        }
        return *this;
    }

    DLLLOCAL QoreModuleCleanupWorkFlag& operator=(const QoreModuleCleanupWorkFlag& old) {
        return *this = old.work;
    }

    DLLLOCAL QoreModuleCleanupWorkFlag& operator=(QoreModuleCleanupWorkFlag&& old) noexcept {
        if (this != &old) {
            if (work) {
                qore_module_cleanup_work_end();
            }
            work = old.work;
            old.work = false;
        }
        return *this;
    }

    DLLLOCAL operator bool() const {
        return work;
    }

private:
    bool work = false;
};

//! The sandboxes of the calls that enclose the code that a sandbox governs, for work that continues that code
/** The sandbox that governs code is that of the innermost Program with a sandbox of its own; the calls that this
    Program was entered from can have sandboxes, too, whose interrupts end the code as well (see
    qore_check_program_interrupt() and "Enclosing sandboxes" in design/cooperative-cancellation.md).  A thread finds
    them on its stack; a context that continues the code elsewhere (a thread that it starts, a task, a timer, a step of
    an asynchronous operation) records them here.  Empty, without an allocation, where only the governing sandbox is
    found.  Holds references
*/
class QoreEnclosingSandboxes {
public:
    QoreEnclosingSandboxes() = default;

    DLLLOCAL QoreEnclosingSandboxes(const QoreEnclosingSandboxes& other);

    DLLLOCAL QoreEnclosingSandboxes(QoreEnclosingSandboxes&& other) noexcept : managers(std::move(other.managers)) {
        other.managers.clear();
    }

    DLLLOCAL ~QoreEnclosingSandboxes();

    QoreEnclosingSandboxes& operator=(const QoreEnclosingSandboxes&) = delete;

    DLLLOCAL QoreEnclosingSandboxes& operator=(QoreEnclosingSandboxes&& other) noexcept {
        managers.swap(other.managers);
        return *this;
    }

    //! Adds a sandbox (the members of a composition) unless it is recorded already or a member of one of the others
    /** @param sm the sandbox to add
        @param known1 a sandbox that is known without this record, or nullptr
        @param known2 another one, or nullptr

        May throw std::bad_alloc
    */
    DLLLOCAL void add(QoreSandboxManager* sm, const QoreSandboxManager* known1, const QoreSandboxManager* known2);

    DLLLOCAL bool empty() const {
        return managers.empty();
    }

    //! Returns the sandbox that a thread of the code counts against (referenced)
    /** The result is only for counting: it does not govern anything.  It is \a governing itself if no enclosing sandbox
        has a thread limit, otherwise a composition, whose members are counted once each, and all or none of them

        @param governing the sandbox that governs the code that starts the thread, not nullptr

        May throw std::bad_alloc
    */
    DLLLOCAL QoreSandboxManager* threadAccountRef(QoreSandboxManager* governing) const;

    //! Returns true if both hold the same sandboxes, in any order
    DLLLOCAL bool same(const QoreEnclosingSandboxes& other) const;

    DLLLOCAL const std::vector<QoreSandboxManager*>& get() const {
        return managers;
    }

private:
    std::vector<QoreSandboxManager*> managers;
};

//! Adds the sandboxes of all calls that the current thread is in to \a out, without those of \a known1 and \a known2
/** May throw std::bad_alloc; \a out then holds the sandboxes added before

    @param out the sandboxes are added here
    @param known1 a sandbox that is known without this record, or nullptr
    @param known2 another one, or nullptr
    @param capture true for the record of work that continues the code elsewhere: work that is started in an applied call
    context belongs to that context alone, so the calls that the code that applied it is in are left out (see
    QoreCallBoundary)
*/
DLLLOCAL void qore_get_enclosing_sandboxes(QoreEnclosingSandboxes& out, const QoreSandboxManager* known1,
    const QoreSandboxManager* known2, bool capture);

class QoreSandboxContext;
class QoreSandboxProvenanceHelper;
class ProgramThreadCountContextHelper;
class QoreAccessRefusalCounts;

//! Returns where the accesses refused to asynchronous operations of the calling code are counted for its thread; in a
//! step or a callback of such an operation, those of the thread that submitted it (nullptr = not counted for a thread)
/** The counts belong to every context that holds them and to the thread, and outlive the thread.  Can throw
    std::bad_alloc (qore#10461)
*/
DLLLOCAL std::shared_ptr<QoreAccessRefusalCounts> qore_get_async_access_refusals();

//! As qore_get_async_access_refusals(), for an operation that no sandbox governs: nullptr while the process has had no
//! sandbox manager
/** Such an operation is refused an access only by the sandbox of the code that created an object that it uses
    (qore#10461)
*/
DLLLOCAL std::shared_ptr<QoreAccessRefusalCounts> qore_get_host_async_access_refusals();

//! The state of a thread that the walk over the sandboxes of its calls starts from; see visit_thread_call_sandboxes()
struct QoreThreadCallState {
    const QoreProgram* pgm;
    const ProgramThreadCountContextHelper* pgm_ctx;
    const QoreSandboxProvenanceHelper* provenance;
    const QoreSandboxContext* sandbox_context;
    const ProgramThreadCountContextHelper* sandbox_context_pgm_ctx;
    const QoreSandboxContext* inherited_sandbox_context;
    const QoreProgram* call_program_context;
    size_t foreign_entries;
    //! the number of captures applied: with more than at a mark, the inherited context was applied after it, also if it
    //! is the same one again
    size_t capture_depth;
};

//! Marks where a sandbox context is applied to code that still runs inside of the calls that the thread is in
/** A sandbox context that is applied to a thread is that of an operation, a task or a thread that began elsewhere: the
    calls that the thread is in are not those of the code that then runs.  Two contexts are different, and the walk over
    the sandboxes of the calls goes on to the calls below this mark:
    - that of a governed call (SandboxManager::callGoverned(), callGovernedComposed()), which its caller waits for;
    - that of a call context (with_call_context(), QoreCallContextHelper): the work belongs to the context, and it runs
      in the call of the code that applied it.  Both end it with an interrupt.  What the work starts belongs to the
      context alone, so a capture ends here.

    Created before the context is applied and destroyed after it is removed, on the same thread.  Allocates nothing
*/
class QoreCallBoundary {
public:
    //! @param governed the context of a governed call, or nullptr for a call context
    DLLLOCAL explicit QoreCallBoundary(const QoreSandboxContext* governed);

    DLLLOCAL ~QoreCallBoundary();

    QoreCallBoundary(const QoreCallBoundary&) = delete;
    QoreCallBoundary& operator=(const QoreCallBoundary&) = delete;

    //! the state of the thread before the context was applied
    QoreThreadCallState below;
    //! the context of a governed call, or nullptr for a call context
    const QoreSandboxContext* governed;
    //! the next one further out, or nullptr
    const QoreCallBoundary* prev = nullptr;
    //! the number of module initialization barriers of the thread when the context was applied
    size_t barriers = 0;
};

//! Returns true if two contexts have the same governing sandboxes and restrictions, whatever sandboxes enclose them
DLLLOCAL bool qore_sandbox_context_same_governing(const QoreSandboxContext& a, const QoreSandboxContext& b);

//! Returns the sandbox that a thread started by a builtin method for its caller counts against (referenced)
/** See QoreEnclosingSandboxes::threadAccountRef()

    @param governing the sandbox that governs the caller, or nullptr
    @param xsink \c MEMORY-ALLOCATION-ERROR if the memory for the result cannot be allocated
    @param receiver the object of the method, whose own sandbox does not count, if any (see QoreProvenanceFrameSkip)

    @return the manager, or nullptr if \a governing is nullptr or an exception was raised
*/
DLLLOCAL QoreSandboxManager* qore_sandbox_thread_account_ref(QoreSandboxManager* governing, ExceptionSink* xsink,
    const QoreObject* receiver = nullptr);

//! The sandbox managers that govern the current thread, captured to continue an operation on another thread
/** An operation started by sandboxed code (possibly through module code running in an unsandboxed Program) and
    continued on a callback worker must be governed by the sandbox of the thread that started it: the worker's own
    Program context does not include the sandboxed caller.  Apply the context with QoreSandboxContextHelper.

    The object is immutable after construction.
*/
class QoreSandboxContext : public QoreReferenceCounter {
public:
    //! Captures the sandbox managers that govern the current thread
    /** @param capture_budgets true for a continuation of the current call on another thread (a thread it starts, a
        pool task, an async I/O operation), which shares the call budgets of the thread (see
        design/sandbox-resource-limits.md); false for sandbox provenance, where code created under a sandbox runs
        later as a new call with budgets of its own
    */
    DLLLOCAL QoreSandboxContext(bool capture_budgets = true);

    //! The kinds of context of work that the module cleanup waits for; see QoreSandboxContext(const
    //! QoreSandboxContext*, ModuleCleanupWork)
    enum class ModuleCleanupWork {
        //! an operation that work of the cleanup submitted: the cleanup waits for it until its deadline (qore#7027)
        Submitted,
        //! an operation that the cleanup canceled: its work cannot start new asynchronous work (qore#7027)
        Canceled,
    };

    //! Selects the constructor that copies only the module cleanup flags of a context
    enum class ModuleCleanupFlagsOnly {
        Flags,
    };

    //! Creates a context that governs as no sandbox does and carries only the given module cleanup flags: that it is
    //! work that the module cleanup handed over (@ref module_cleanup_delegate), and that its operation was canceled
    //! (@ref module_cleanup_canceled); it is not counted by the cleanup (@ref module_cleanup_work)
    /** For code of the host that runs for work of other code that the module cleanup handed over (the timer callback
        of the host for a timer of that work, qore#7010): the code is part of the cleanup, but runs in the context of
        the host, without the sandbox, budgets, restrictions or work generation of the other code.  Allocates nothing
    */
    DLLLOCAL QoreSandboxContext(bool delegate, bool canceled, ModuleCleanupFlagsOnly)
            : module_cleanup_delegate(delegate), module_cleanup_canceled(canceled) {
    }

    //! Creates a context that governs as \a src does (or as no sandbox does, if \a src is nullptr) and is work that
    //! the module cleanup hands over (@ref module_cleanup_delegate) and waits for (@ref module_cleanup_work)
    /** For an operation that the module cleanup cancels or that its work submits: what the operation then runs is
        part of the cleanup (see qore_close_module_programs()), while its sandbox stays the one of the code that
        started it.  Takes its own references to the managers and budgets of \a src; may throw std::bad_alloc
    */
    DLLLOCAL QoreSandboxContext(const QoreSandboxContext* src, ModuleCleanupWork kind);

    //! Selects the constructor that copies a context without its module cleanup flags
    enum class CopyGoverning {
        Copy,
    };

    //! Creates a context that governs as \a src does (or as no sandbox does, if \a src is nullptr), without the module
    //! cleanup flags of \a src
    /** For the provenance of an object that is owned as another object (qore_sandbox_owned_creation_context()).  Takes
        its own references to the managers and budgets of \a src; may throw std::bad_alloc
    */
    DLLLOCAL QoreSandboxContext(const QoreSandboxContext* src, CopyGoverning) {
        copyGoverning(src);
    }

    DLLLOCAL ~QoreSandboxContext();

    //! Copies the properties of \a src that decide how the context governs, and takes references to its managers and
    //! budgets; for the constructors only
    DLLLOCAL void copyGoverning(const QoreSandboxContext* src);

    DLLLOCAL void ref() const { ROreference(); }
    DLLLOCAL void deref() const { if (ROdereference()) { delete this; } }

    DLLLOCAL QoreSandboxContext(const QoreSandboxContext&) = delete;
    DLLLOCAL QoreSandboxContext& operator=(const QoreSandboxContext&) = delete;

    //! The manager for all purposes except policy checks (referenced), or nullptr
    QoreSandboxManager* manager = nullptr;
    //! The manager for policy checks (referenced), or nullptr; see qore_find_thread_sandbox_policy_manager_ref()
    QoreSandboxManager* policy_manager = nullptr;
    //! The ID of the Program that @ref manager was found on, or 0
    qore_program_id_t pgm_id = 0;
    //! All contributing Program IDs, without retaining their Programs
    std::vector<qore_program_id_t> program_ids;
    //! Provenance is additive even when an ordinary inherited sandbox is shadowed by a nearer Program.
    QoreSandboxManager* provenance_manager = nullptr;
    QoreSandboxManager* provenance_policy_manager = nullptr;
    //! The sandboxes of the calls that enclose the capturing code, besides @ref manager and @ref provenance_manager,
    //! for a continuation, empty otherwise: their interrupts end the work that continues it as well
    QoreEnclosingSandboxes enclosing;
    //! The call budgets of the capturing thread (referenced) for a continuation, empty otherwise
    QoreSandboxBudgetList budgets;
    //! The number of interrupts requested when a continuation was captured (see qore_sandbox_interrupt_serial)
    uint64_t interrupt_serial = UINT64_MAX;
    //! The calls of a continuation of code whose limits cannot be enforced (see ThreadData::splitLostRest())
    /** Taken by the thread that runs the continuation, which gives back what it leaves
    */
    mutable std::atomic<int> lost_rest_calls{QORE_SANDBOX_REST_CALLS};
    //! The monotonic time at which the time of the code of the host ends, once a time or memory limit was found
    /** 0 before; set when the continuation is captured after that, and by the first run that finds the limit, so that
        no further run starts that time again
    */
    mutable std::atomic<int64> host_deadline_us{0};
    //! true if the context was captured in a trusted build (see QoreSandboxBudgetStack::attach())
    bool in_build = false;
    //! true for the context of a call reference (not of an object): a method of a lent object that a reference that
    //! restricted code created calls runs for that code (qore#7052)
    bool reference = false;
    //! the isolation of the trusted build in which the context was captured (referenced), or nullptr: it holds in the
    //! continuation as well (qore#6536)
    QoreSandboxIsolation* isolation = nullptr;
    //! The functional-domain restrictions of the code that created an object or call reference of library module code
    //! (sandbox provenance only; qore#6520)
    /** Recorded when restricted code, or library code that restricted code called, creates the object or call
        reference: the code that runs it later (a library registry that a library module's initialization fires, where
        the caller walk stops at the module initialization barrier) is checked against them, see
        qore_get_provenance_origin_restrictions()
    */
    QoreParseOptions origin_restrictions;
    //! true if the own code of a library module created the call reference or closure and recorded all of its
    //! @ref origin_restrictions for its caller (qore#9229)
    /** The restrictions then count for the code that the reference runs and for the code called from it until a
        Program that is not a module's is entered: the code of that Program decides for itself, as on a direct call
        from library code (see qore_get_calling_code_restrictions_intern()).  Not copied with the context
        (copyGoverning()): a copy counts all of its origin restrictions (fails closed)
    */
    bool library_origin = false;
    //! true for the builtin origin of an object (qore_object_private::builtin_origin, QoreBuiltinOriginFrame): it counts
    //! only for the builtin code of the call that applied it, not for code that runs after a switch to another Program
    //! since (the object's own user methods that the builtin method calls back) (qore#7039)
    bool builtin_origin = false;
    //! The restrictions that a Program that the code that created an object or call reference would create takes
    /** Recorded with the restrictions of that code (@ref origin_restrictions) for the methods of the object (of a
        builtin or a module's class) or the code of the call reference (qore_record_program_creation_restrictions(),
        qore_capture_call_reference_origin()): the creation of a Program and the parsing of code in one count these
        instead while the record holds (QoreProgramCreationRecord::get() with @ref origin_restrictions), as they
        would for that code itself (qore#7039)
    */
    QoreProgramCreationRecord program_creation;

    //! The generation of the work of the capturing code, for a continuation (runtime_get_thread_generation()), or 0
    /** The work that the context continues on another thread (a step or a callback of a poll operation, the callback
        of a timer) runs with it: a worker of the async I/O controller does not share one generation between the work
        of different callers (qore#7010)
    */
    uint64_t work_gen = 0;
    //! true if the code that captured the context is sandboxed or acts for sandboxed code (see
    //! qore_caller_is_sandboxed()): the exceptions of the C++ steps that the context's operation runs on the async I/O
    //! thread are raised for it (see QoreExceptionOriginScope; qore#7232)
    /** Set by capture_async_io_sandbox_context() only
    */
    bool origin_sandboxed = false;
    //! the ID of the sandboxed Program of that code, or 0 if it is not known
    qore_program_id_t origin_pgm_id = 0;
    //! The owner of the asynchronous operation or timer that the context was captured for, or an empty string
    /** Set by capture_async_io_sandbox_context() only, and only in a context with a sandbox.  The references that are
        released in this context count for the owner (see QoreCallDispatchTypes::AsyncWorkItem::release_counted).  Not
        copied with the governing properties: other work that runs in a copy isn't work of the operation
    */
    std::string async_owner;
    //! where the accesses that are refused to the operation's steps and callbacks, on whatever thread they run, are
    //! counted for the thread that submitted it (qore#10461); set by capture_async_io_sandbox_context() only, for code
    //! that a sandbox governs or that has restrictions
    std::shared_ptr<QoreAccessRefusalCounts> access_refusals;
    //! The functional-domain restrictions of the code that captured the context (qore_get_calling_code_restrictions())
    /** Work that the context continues on another thread (a step of a poll operation on a worker of the async I/O
        controller, a task of a pool that applies a QoreSandboxCapture) runs for that code: the restrictions replace
        those that the worker thread got from the code that started it while the work runs (qore#6844)
    */
    QoreParseOptions caller_restrictions;
    //! The restrictions of the code that captured the context as qore_caller_lent_to_restricts_domain() sees them: a
    //! lent object's method lends nothing to them, so the work continued for a borrower is still the borrower's for
    //! the checks that do not lend (qore#6844)
    QoreParseOptions lent_to_restrictions;
    //! The restricting parse options of the governed Programs of the SandboxManager::callGoverned() and
    //! SandboxManager::callGovernedComposed() calls that the context is the context of or was captured in (qore#9727)
    /** Set by the governed call from the options of its governed Program and carried by every capture made in its
        scope (an object or call reference created in it, a thread or task that it starts, an asynchronous operation)
        and by copies (copyGoverning()); a capture in a nested governed call takes those of the outer one too.  They do
        not change what the host's code may do in the call (its own domains decide, as designed), and they are not
        lent by a policy barrier or capability; they count only where library code evaluates input as code for the
        governed Program (qore_caller_or_governed_restricts_domain())
    */
    QoreParseOptions governed_restrictions;
    //! The restrictions that a Program that the code that captured the context would create takes, recorded for
    //! @ref caller_restrictions by QoreSandboxCapture, whose QoreSandboxCaptureHelper applies them to the thread: they
    //! count for the creation of Programs in the work instead (not recorded for the other contexts; qore#7039)
    QoreProgramCreationRecord caller_program_creation;
    //! True if the capturing code ran as part of a lent Program call (QoreLentProgramInfoHelper): the work that the
    //! context continues runs as part of it (qore#7693)
    bool lent = false;
    //! with \a lent, the host Program called (with a dependency reference), or nullptr if its record could not be
    //! pushed (the work answers as for a borrower that is not known)
    const QoreProgram* lent_target = nullptr;
    //! with \a lent, the borrower's Program (with a dependency reference), or nullptr
    const QoreProgram* lent_borrower = nullptr;
    //! with \a lent, true if the record is a debugger-only record (see QoreLentProgramRecord::debugger_only;
    //! qore#8782)
    bool lent_debugger_only = false;
    //! with \a lent, true if the record is one of a sandboxed borrower or carried from a chain with one (see
    //! QoreLentProgramRecord::sandboxed_borrower; qore#9624)
    bool lent_sandboxed_borrower = false;
    //! true if the capturing code acts for a borrower that does not hold the DEBUGGER domain: a lent call of the chain
    //! that it runs in has one (also without \a lent), or its own Program does not hold the domain (see
    //! qore_lent_capture_lacks_debugger(); qore#8782); carried with the record of the call (with \a lent), and for
    //! an asynchronous step to the thread (ThreadData::thread_lent_lacks_debugger)
    bool lent_lacks_debugger = false;
    //! True for a continuation that the module cleanup hands over (qore_module_cleanup_delegation() in the capturing
    //! thread): it can enter the Programs of the modules while the cleanup has closed them, applied with
    //! QoreModuleCleanupDelegateHelper (see qore_close_module_programs())
    bool module_cleanup_delegate = false;
    //! Counts the context while it exists, if it was created for an operation that the module cleanup cancels
    /** Set by QoreSandboxContext(const QoreSandboxContext*, bool): the operation's work items and references share the
        context, so it exists until the last of them has ended, which the module cleanup waits for (qore#6928)
    */
    QoreModuleCleanupWorkFlag module_cleanup_work;
    //! True if the context was created for an operation that the module cleanup canceled (qore#7027)
    /** The operation's work (its abort(), its onComplete(), the release of its references) cannot start new
        asynchronous work: see AsyncIoControllerPriv::checkModuleCleanupNewWork()
    */
    bool module_cleanup_canceled = false;
    //! True if only the sandbox that the capturing thread inherited from the code that started it governed the
    //! capture (no sandboxed Program, continued operation or provenance of its own): host code that ran in a thread
    //! that sandboxed code started.  Such a context does not count for qore_scope_creator_is_sandboxed(),
    //! as the inherited sandbox itself does not
    bool inherited_only = false;
    //! True if the capturing code's current Program is sandboxed (its manager or its flag): the code that started a
    //! thread with this context was sandboxed code itself (ex: call_async() or parallel_map() with a callable that
    //! host code created), not the API of a host that starts a thread for a sandboxed caller.  The thread-start
    //! context of such a thread counts for qore_scope_creator_is_sandboxed()
    bool capturer_sandboxed = false;
    //! True if the capturing code's current Program is a module's Program: for the context that a thread starts with,
    //! the thread was started by module code, whose work can serve every caller of the module and so runs for no
    //! application (qore#7010), also the host code that it calls (qore#7148)
    bool capturer_module = false;
    //! True if the capturing code was restricted, or acted for restricted code, when the context was captured
    //! (qore_caller_has_restricted_code(), which fails closed, but does not count a deleted Program whose sandboxes all
    //! trusted its code; qore#7737, qore#9373)
    /** The managers that the context records do not tell it alone: code that a trusted (governed) sandbox governs and
        that runs for restricted code (restricted code called it) is restricted, while the context records only the
        trusted manager; what that code creates (a callback, a call reference, an object) stays restricted with it
        (qore_sandbox_context_is_restricted())
    */
    bool restricted = false;
    //! True if the capturing code was refused uncontrolled APIs by the policy lookup of its sandboxes when the context
    //! was captured (qore_sandbox_allows_uncontrolled_apis() with the \c Policy purpose); implies \a restricted
    /** The restriction that the work that continues the context keeps for a policy lookup
        (qore_thread_reached_context_restricted(); qore#8947).  \a restricted is decided through a policy barrier and
        a system-policy capability, as code is restricted whatever policy governs it, but the policy lookup of the
        capturing code is not: code that runs in a policy barrier or a system-policy capability is not refused
        uncontrolled APIs by the sandboxes of the callers outside it, and the work that it continues is not either
        (a datasource that the host's code creates in a barrier for a sandboxed request, for example, whose
        option-setter record is decided by a policy lookup that finds no manager there)
    */
    bool policy_restricted = false;
    //! The application that the capturing code acted for (see qore_aio_caller_app_id()), QORE_NO_PROGRAM_ID for none,
    //! or 0 if no sandbox governed it (qore#7148)
    /** The host's code that continues the context (in a thread or a task that the capturing code started or submitted,
        in the callback of its operation, or in an object or closure that it created) acts for this application: the
        work that code hands off acts for the application that the code acted for when it handed it off
    */
    qore_program_id_t app_id = 0;
    //! The origin of the call chain of the capturing code, for work that the context continues (qore#8257)
    /** Set by the captures of work (a ThreadPool task, an asynchronous I/O operation or timer) and applied with
        QoreChainOriginScope where the work runs; QCO_UNKNOWN unless set (also before the first host attestation)
    */
    QoreChainOrigin chain_origin;
    //! True for the provenance of a call reference or closure to code that is not a module's, created by untrusted
    //! code or by code on a thread whose chain origin is not clean (qore#8257)
    /** Counted only by the host attestation's walk of the call chain: it restricts nothing and is governed by no
        manager, so the other rules that look at provenance frames are unaffected
    */
    std::atomic<bool> attest_untrusted{false};
    //! The ID of the Program whose code created a call reference to the code of another Program that is not a
    //! module's, when the creating Program is not in every allowed set of a host attestation that the code's Program
    //! is in, or 0 (qore#8257)
    /** Counted only by the host attestation's walk, as a frame of that Program: a reference that an unrestricted
        Program outside an attestation's allowed set created to the host's code is not attested when the host calls it
    */
    qore_program_id_t attest_creator_id = 0;
    //! The attestation mask of the chain origin of a thread on which a reference or closure to the code of a Program
    //! that is not a module's was created, when it lacks bits of that Program's mask; all bits otherwise (qore#8257)
    /** Counted only by the host attestation's walk: a host closure created on a thread that an unrestricted Program
        outside an attestation's allowed set started is not attested when the host calls it later
    */
    uint64_t attest_origin_mask = ~static_cast<uint64_t>(0);

    //! returns true if the context records nothing but the host attestation's tag (qore#8257): the rules other than
    //! the attestation treat it as no context
    DLLLOCAL bool isAttestTagOnly() const {
        return (attest_untrusted.load(std::memory_order_relaxed) || attest_creator_id || ~attest_origin_mask)
            && !manager && !policy_manager && !provenance_manager && !provenance_policy_manager
            && !origin_restrictions && !governed_restrictions && !restricted && !origin_sandboxed
            && !capturer_sandboxed && program_ids.empty()
            && !program_creation.carries();
    }
};

class ProgramThreadCountContextHelper;

//! What the thread has found out about the exceeded limits of the code that it runs, and the calls that are left
/** A continuation (a task, an asynchronous operation) has its own, so that nothing of it stays on the thread for the
    code that runs there afterwards; see ThreadData::enterContinuation()
*/
struct QoreLimitCallState {
    //! The calls that are left to code of the host that sandboxed code called, by the switch to its Program
    /** Only while a limit or an interrupt of the thread's sandbox is pending; see ThreadData::takeHostRestCall()
    */
    class HostRest {
    public:
        //! Takes a call; returns false if nothing is left: the calls that follow are those of the cleanup
        /** @param end_us the monotonic time until which any number of calls can be made
        */
        DLLLOCAL bool take(int64 end_us) {
            uint32_t old = state.load(std::memory_order_acquire);
            while (true) {
                if (old & CallMask) {
                    if (state.compare_exchange_weak(old, old - 1, std::memory_order_acq_rel)) {
                        return true;
                    }
                    continue;
                }
                if (q_get_monotonic_us() < end_us) {
                    return true;
                }
                if (startCleanup(old)) {
                    return false;
                }
            }
        }

        //! Takes the calls of a new thread (HostThreadRest::Calls)
        /** @param end_us the time of the starting code, which is that of all threads that share the rest

            @return the number of counted calls that were taken: fewer in the time in which any number can be made, or
            -1 if nothing is left
        */
        DLLLOCAL int takeThread(int64 end_us);

        //! Gives back counted calls that a thread has not used
        DLLLOCAL void giveBack(int n) {
            state.fetch_add(n, std::memory_order_acq_rel);
        }

        //! Returns the monotonic time at which the time of the threads that share the rest ends
        DLLLOCAL int64 getThreadEnd() const {
            return thread_end_us.load(std::memory_order_acquire);
        }

    private:
        //! the calls that are left, in the low bits
        static constexpr uint32_t CallMask = 0xffff;
        //! set once the calls were used up and an exception was raised: the calls are those of its cleanup
        static constexpr uint32_t Cleanup = 0x10000;
        static_assert(2 * QORE_SANDBOX_REST_CALLS <= CallMask);

        //! Gives the calls of the cleanup when nothing is left, once
        /** @param old the state found; set to the current one if it has changed

            @return false if the state has changed
        */
        DLLLOCAL bool startCleanup(uint32_t& old) {
            return (old & Cleanup) || state.compare_exchange_weak(old, Cleanup | QORE_SANDBOX_REST_CALLS,
                std::memory_order_acq_rel);
        }

        //! the threads that the code starts share the rest with it (qore_check_limited_thread_start())
        /** No lock: a process that is forked while another thread takes a call could not take one
        */
        std::atomic<uint32_t> state{QORE_SANDBOX_REST_CALLS};
        //! see getThreadEnd(); 0 if no thread shares it
        std::atomic<int64> thread_end_us{0};
    };
    std::map<const ProgramThreadCountContextHelper*, std::shared_ptr<HostRest>> host_rests;

    //! What a thread shares with the code of the host that started it when a limit was exceeded or an interrupt pending
    /** The start takes the first calls of the thread, so that code on whose end the starting code waits runs, with the
        calls of its exit blocks and after those of the thread entry handler.  What the thread does not use, as it was
        not started or has ended, is given back, but for one call of a thread that ran: where calls are not counted (in
        a critical section), a thread that starts its successor would never end otherwise
    */
    class HostThreadRest {
    public:
        //! the calls that a start takes
        static constexpr int Calls = 10;

        DLLLOCAL HostThreadRest() = default;
        DLLLOCAL HostThreadRest(HostThreadRest&& old) noexcept {
            swap(old);
        }
        DLLLOCAL HostThreadRest& operator=(HostThreadRest&& old) noexcept {
            swap(old);
            return *this;
        }

        DLLLOCAL ~HostThreadRest() {
            const int unused = counted - std::max(Calls - own, started ? 1 : 0);
            if (rest && unused > 0) {
                rest->giveBack(unused);
            }
        }

        DLLLOCAL explicit operator bool() const {
            return static_cast<bool>(rest);
        }

        DLLLOCAL void swap(HostThreadRest& other) noexcept {
            rest.swap(other.rest);
            std::swap(own, other.own);
            std::swap(counted, other.counted);
            std::swap(started, other.started);
            std::swap(limited, other.limited);
            std::swap(serial, other.serial);
        }

        //! Takes the calls of a new thread from the rest of the starting code; returns false if nothing is left
        DLLLOCAL bool start(const std::shared_ptr<HostRest>& from, int64 end_us) {
            assert(!rest);
            const int n = from->takeThread(end_us);
            if (n < 0) {
                return false;
            }
            rest = from;
            own = Calls;
            counted = n;
            return true;
        }

        //! Notes that the thread runs
        DLLLOCAL void setStarted() {
            started = true;
        }

        //! Takes a call of the thread
        DLLLOCAL bool take(int64 end_us) {
            if (own) {
                --own;
                return true;
            }
            return rest->take(std::min(end_us, rest->getThreadEnd()));
        }

        DLLLOCAL const std::shared_ptr<HostRest>& get() const {
            return rest;
        }

        //! true if a time or memory limit was exceeded at the start
        bool limited = false;
        //! the serial of the interrupts at the start: those before it are the ones that the starting code found
        uint64_t serial = 0;

    private:
        std::shared_ptr<HostRest> rest;
        //! the calls that the start took for the thread and that are left
        int own = 0;
        //! the number of them that were counted
        int counted = 0;
        //! true once the thread runs
        bool started = false;
    };

    //! What the thread shares with the code of the host that started it, for the code of the host at its root
    /** It is that of one limit or interrupt: with a later one the thread is one that ran before
        (ThreadData::noteRunningCode()).  Set before the thread runs any code
    */
    HostThreadRest root_rest;
    //! The rest that code of the host at the root of an older thread shares with the threads that it starts
    /** The calls of this code are those of the sandboxed code that it runs for, so the code pays for this rest with
        one of them, as sandboxed code does that calls code of the host (ThreadData::takeHostThread())
    */
    std::shared_ptr<HostRest> unswitched_rest;
    //! the calls of a thread of sandboxed code that the starting thread took from what is left to this code
    /** If the first call of the thread is of a call reference whose creating Program has thread entry handlers, the
        call paid at the start goes to the entry of those handlers (QoreCallReferenceCreatorEntry::enterHandlers()),
        also with only an exit handler; the target's own switch then pays again, and can be refused if the rest is used
        up
    */
    int paid_calls = 0;
    //! true in a continuation for whose caller a limit was pending: what is found in it gives that code no new calls
    /** \c outer_ctx does not say so if the caller has no context
    */
    bool in_outer = false;
    //! the innermost context when a continuation started for whose caller a limit was pending, or nullptr
    /** The code of the host in this context and those around it has the calls that are left to it, also if the limits
        of the continuation are others; see ThreadData::noteRunningCode()
    */
    const ProgramThreadCountContextHelper* outer_ctx = nullptr;
    //! true once the thread has found that a time or memory limit is exceeded (see ThreadData::noteLimitPending())
    /** An interrupt is noted in its manager (qore_sandbox_manager_ops::noteInterruptFound()), for each thread
    */
    bool limit_pending_seen = false;
    //! true if a limit was exceeded when the trusted build or the init closure started that the thread runs
    /** It does not see the memory limits of the code that called it, and so cannot find out that they ended
    */
    bool seen_before_build = false;
    //! the monotonic time at which the time of the code of the host ends after an exceeded limit, reported or not
    int64 host_deadline_us = 0;
    //! the calls that are left to sandboxed code whose limits cannot be enforced
    /** Its static budget has no rest (QoreSandboxCallBudget::getTimeRest()).  Threads that such code starts get a half
        of what the starting thread has left, so that they do not make more of it
    */
    int lost_rest_calls = QORE_SANDBOX_REST_CALLS;
    //! the calls that were taken from the context of a continuation (QoreSandboxContext::lost_rest_calls)
    int lost_rest_taken = 0;
    //! the end of the time of the code of the host that was taken from the context of a continuation, or 0
    int64 entered_deadline_us = 0;
    //! when the code was started, by the serial of the interrupts, or UINT64_MAX if it is not that of a continuation
    /** The latest one of all continuations that the thread runs: a context that was captured before an interrupt does
        not make a thread or a task that was started after it an earlier one (see qore_get_thread_interrupt_serial())
    */
    uint64_t started_serial = UINT64_MAX;
};

//! Makes the sandbox manager lookups of the current thread return a captured context while the object exists
class QoreSandboxContextHelper {
public:
    //! Applies the context; the context must remain valid while the helper exists
    /** A context that only keeps the isolation of a trusted build (no sandbox) is not made the thread's sandbox
        context, so that the sandbox lookups of the thread resolve as without it; the isolation of a build that the
        thread runs holds as well (see QoreSandboxBudgetStack::attach(); qore#6536)
    */
    DLLLOCAL QoreSandboxContextHelper(const QoreSandboxContext& ctx);

    DLLLOCAL ~QoreSandboxContextHelper();

    DLLLOCAL QoreSandboxContextHelper(const QoreSandboxContextHelper&) = delete;
    DLLLOCAL QoreSandboxContextHelper& operator=(const QoreSandboxContextHelper&) = delete;

private:
    const QoreSandboxContext* old_ctx = nullptr;
    const ProgramThreadCountContextHelper* old_pgm_ctx = nullptr;
    //! where refused accesses were counted before for the submitter of an asynchronous operation (qore#10461)
    const std::shared_ptr<QoreAccessRefusalCounts>* old_refusals = nullptr;
    //! the context of the operation that a QoreSubmitterScope had set (qore#10461)
    const QoreSandboxContext* old_submitter_context = nullptr;
    bool active = false;
    //! true if the context was made the thread's sandbox context
    bool applied = false;
    //! the context applied
    const QoreSandboxContext& ctx;
    //! the thread's state before
    QoreLimitCallState saved;
};

//! Marks the current thread as ending: a thread start in the code that it still runs does not wait for the OS threads
//! of the sandbox to be joined, as the thread itself is joined after that code (qore#9437)
/** Called before the thread releases its slot of the sandbox's thread limit
*/
DLLLOCAL void qore_set_thread_ending();

//! Counts an OS thread against the thread limit of the sandbox manager that governs it, until the thread is joined
/** A thread stops counting against @ref QoreSandboxManager::setMaxThreads() when it releases its thread slot: a thread
    when its data has been released (QoreInheritedSandbox::releaseSlot()), a pool worker when it leaves the pool
    (ThreadPoolThread::releaseSlot()), and the own thread of a ThreadPool when the pool has stopped and the cancel
    callbacks of its queued tasks have run.  All of these are before the OS thread is joined by a reaper, so threads
    that start and end quickly can exist in much larger numbers than the limit.  This count ends when the thread is
    joined, and is the one that bounds the OS threads (qore#9437).  Moves with the thread: the thread function takes it
    from the ThreadArg or the QoreInheritedSandbox, and hands it to the reaper, which destroys it after the join.
*/
class QoreOsThreadCharge {
public:
    DLLLOCAL QoreOsThreadCharge() = default;
    DLLLOCAL QoreOsThreadCharge(QoreOsThreadCharge&& o) noexcept : sm(o.sm), generation(o.generation) {
        o.sm = nullptr;
    }
    DLLLOCAL QoreOsThreadCharge& operator=(QoreOsThreadCharge&& o) noexcept {
        if (this != &o) {
            reset();
            sm = o.sm;
            generation = o.generation;
            o.sm = nullptr;
        }
        return *this;
    }
    DLLLOCAL ~QoreOsThreadCharge() {
        reset();
    }

    //! Counts an OS thread of \a m (referenced); waits while the limit is reached by threads that ended and are not
    //! joined yet
    /** @param m sandbox manager to charge
        @param xsink exception sink
        @param limit_reached if non-null, set to true without raising if a thread that is ending cannot wait for
        unjoined OS threads at the sandbox thread limit

        @return 0 for OK, -1 if the limit was reached, the wait was cancelled or interrupted, or if the memory for the
        count could not be allocated (\c MEMORY-ALLOCATION-ERROR); nothing was counted
    */
    DLLLOCAL int charge(QoreSandboxManager* m, ExceptionSink* xsink, bool* limit_reached = nullptr);

    //! Counts an OS thread of \a m (referenced) without waiting
    /** @return true if the thread is counted, false if the limit is reached (no exception is raised) or if the memory
        for the count could not be allocated (\c MEMORY-ALLOCATION-ERROR is raised in \a xsink); nothing was counted
        then
    */
    DLLLOCAL bool tryCharge(QoreSandboxManager* m, ExceptionSink* xsink);

    //! Stops counting the thread
    DLLLOCAL void reset();

    DLLLOCAL explicit operator bool() const {
        return sm != nullptr;
    }

    DLLLOCAL QoreOsThreadCharge(const QoreOsThreadCharge&) = delete;
    DLLLOCAL QoreOsThreadCharge& operator=(const QoreOsThreadCharge&) = delete;

private:
    QoreSandboxManager* sm = nullptr;
    //! the generation of the process that counted the thread (see qore_fork_get_generation()): a child process created
    //! with fork() counts from zero
    unsigned generation = 0;

    //! records the count that was made
    DLLLOCAL void set(QoreSandboxManager* m);
};

//! The sandbox that a new thread inherits from the code that starts it
/** Captured in the starting thread by the \c background operator and q_start_thread(), and applied in the new thread
    for its whole life with QoreInheritedSandboxHelper.  The sandbox governs the new thread as the outermost caller
    of everything it runs: a Program on the thread's own program-context stack that has a sandbox manager of its own
    still governs the code it runs, exactly as in a synchronous call from the starting code.  See
    design/thread-sandbox-inheritance.md.

    Capturing counts the new thread against the thread limit of the governing sandbox manager
    (QoreSandboxManager::setMaxThreads()); destroying the object stops counting it.
*/
class QoreInheritedSandbox {
public:
    //! Captures the sandbox that governs the current thread for a thread that it starts
    /** @param xsink raises \c THREAD-CREATION-FAILURE if the governing sandbox has reached its thread limit (unless
        \a limit_reached is given)
        @param rv set to the captured sandbox, or left empty if no sandbox governs the current thread
        @param limit_reached if non-null, set to true without raising when the sandbox thread limit is reached

        @return 0 for OK, -1 if the limit was reached or an exception was raised
    */
    DLLLOCAL static int capture(ExceptionSink* xsink, std::unique_ptr<QoreInheritedSandbox>& rv,
        bool* limit_reached = nullptr);

    DLLLOCAL ~QoreInheritedSandbox();

    //! Stops counting the thread against the thread limit; the sandbox still governs the thread
    /** Called when the object is destroyed: at the end of a thread after the thread's data has been released, before
        it publishes its \c FINISHED event (qore#9751)
    */
    DLLLOCAL void releaseSlot();

    //! Takes the count of the OS thread, which the thread function keeps until the thread is joined (qore#9437)
    DLLLOCAL QoreOsThreadCharge takeOsCharge() {
        return std::move(os_charge);
    }

    DLLLOCAL QoreInheritedSandbox(const QoreInheritedSandbox&) = delete;
    DLLLOCAL QoreInheritedSandbox& operator=(const QoreInheritedSandbox&) = delete;

    //! The captured sandbox
    const QoreSandboxContext ctx;

private:
    //! The manager the thread is counted against (referenced), or nullptr
    QoreSandboxManager* counted = nullptr;

    //! The count of the OS thread against the limit of the manager, until the thread function takes it
    QoreOsThreadCharge os_charge;

    DLLLOCAL QoreInheritedSandbox() = default;
};

//! Starts a thread like q_start_thread(), and counts it against the thread limit of \a os_sm until it is joined
/** For a worker of a pool that the sandbox \a os_sm governs: the pool counts the worker in its slots itself, and the
    OS thread is bounded by the same limit (qore#9437).  \a os_charge is the count of the new OS thread, which the
    thread takes over if it is started (it is left as it was if not), or nullptr
*/
DLLLOCAL int q_start_thread_charged(ExceptionSink* xsink, q_thread_t f, void* arg, int flags,
        QoreOsThreadCharge* os_charge);

//! Starts a thread like q_start_thread(), with optional sandbox-limit reporting and an exit counter decremented
//! in q_run_thread() after the thread's teardown and sandbox slot release (qore#10392)
/** @param xsink exception sink
    @param f thread entry function
    @param arg argument passed to \a f
    @param sandbox_limited if non-null, initialized to false; if the thread is refused by the governing sandbox's
    thread limit, set to true without raising an exception and -1 is returned
    @param exit_counter if non-null, incremented only once the thread is ready to start (rolled back if thread
    creation fails) and decremented in q_run_thread() after the thread has finished teardown and released its sandbox
    thread slot

    @return the new thread's TID, or -1 on error or sandbox thread limit refusal
*/
DLLLOCAL int q_start_thread_with_exit_counter(ExceptionSink* xsink, q_thread_t f, void* arg,
        bool* sandbox_limited, QoreCounter* exit_counter);

//! Finds the Program whose code called the running code: the caller Program (qore#6852)
/** The caller Program is the first Program, from the running code outward, that is not a module's Program: library
    code that serves a call does not hide the code it serves.  The walk follows the Program switches of the thread,
    which every execution mode records at each call into another Program's code, and the switches of
    QoreProgramContextHelper; it adds no work to calls.

    @param pgm set to the caller Program, or nullptr if it is unknown; not referenced, valid during the call
    @param id set to its ID, or QORE_NO_PROGRAM_ID if it is unknown

    @return 0 if the caller Program was found, -1 if it is unknown: the walk reached a Program that a trusted build
    created, a trusted build's barrier, or the start of the thread without finding one
*/
DLLLOCAL int qore_find_caller_program(QoreProgram*& pgm, qore_program_id_t& id);

//! The code that made the call immediately before the running code (qore#7302); see qore_get_immediate_caller()
struct QoreImmediateCallerInfo {
    //! the Program of the immediate caller's code (not referenced, valid during the call)
    const QoreProgram* pgm = nullptr;
    //! the ID of \a pgm
    qore_program_id_t pgm_id = QORE_NO_PROGRAM_ID;
    //! the name of the module whose code it is, or nullptr if it is not the code of a registered module (valid while
    //! the module's Program exists, as \a pgm)
    const std::string* module_name = nullptr;
    //! true if it is the code of a library module (a module loaded from a trusted path)
    bool library_module = false;
    //! true if it is restricted code (see qore_get_immediate_caller())
    bool restricted = true;
    //! the number of the immediate caller's frame: the number of switches between the code of different Programs
    //! below it on the thread's stack
    int64 frame = -1;
    //! the number of the outermost frame of the unbroken run of trusted code that ends with the immediate caller, or
    //! -1 if the immediate caller is restricted
    int64 trusted_frame = -1;
};

//! Finds the immediate caller of the running code (qore#7302)
/** The running code is the code of the current Program (the code that calls the library function that asks); its
    immediate caller is the code of the nearest frame below it on the thread's stack whose Program is another one: the
    running code's own calls within its Program (the nested functions and methods of a module) are not frames, and
    neither are its Program's frames directly below it.  Calls within a Program
    switch nothing, so the frames are those of the switches between the code of different Programs, which every
    execution mode records (the program context helpers and QoreProgramContextHelper); a closure runs in the Program
    that compiled it, and so does the code of a call reference.

    The immediate caller is restricted if its Program's code is restricted (a Program that is not a module's with a
    restriction or a sandbox, the code compiled in such a Program that runs in another one, a module that is not
    library code whose Program has a restriction or a sandbox), or if a closure or call reference that restricted or
    sandboxed code created (its provenance) was called while the immediate caller's code or the running code ran: the
    running code was then called through code that restricted code chose; or if an object that code restricted from a
    domain that a host grant lends (file system, network, external information) created had a method called then (an
    object runs its class's code, but such an object was created outside any grant: the objects that a lent method
    creates for its borrower are lent and have none of those restrictions); or, for an immediate caller that is not
    library module code, if the thread runs for code that is not trusted (qore_get_thread_origin_facts(); qore#8256):
    the sandbox that it inherited from the code that started it, or the sandbox context of the operation or task that
    it continues, is untrusted (qore_sandbox_context_is_untrusted()), or the code that started the thread or submitted
    its work had functional-domain restrictions (ThreadData::thread_caller_restrictions).  The
    provenance of a reference or object is applied by the code that calls it, so it makes that code's frame
    restricted, not the frame of its target: a call reference of restricted code to library code makes its caller's
    frame end the run of trusted code (\a trusted_frame), while the library code that it reaches is still that
    library's code.

    It is unknown, and the function returns -1, if the walk reaches the start of the thread, a module initialization
    barrier (the initialization of library code, a trusted build), or the start of work that the thread runs for
    other code (QoreCallerProgramScope) before it finds the immediate caller, or if the frames cannot be recorded for
    lack of memory.  Adds no work to calls: the walk is made only when the function is called.

    @param info set to the immediate caller

    @return 0 if the immediate caller was found, -1 if it is unknown
*/
DLLLOCAL int qore_get_immediate_caller(QoreImmediateCallerInfo& info);

//! Finds the caller of the running code past the frames of the given library modules (qore#8966)
/** As qore_get_immediate_caller(), but the frames below the running code's own frames that are the code of the
    library modules named in \a modules are passed: \a info is set to the first frame below them that is other code.
    The caller is unknown, and the function returns -1, where the walk would pass a frame in which a closure or call
    reference that restricted or sandboxed code created was called (also a frame of the running code), as the code
    below it is not known to have made the call through the named modules only, and where qore_get_immediate_caller()
    would find no caller for a frame that it reaches.  A module of another name, the code of a module that is not
    library code (one loaded by its path) and the code of any other Program end the walk: \a info is then that code,
    as the caller.

    Library code uses it to tell that a call reached it from a given caller through the code of a known set of library
    modules only: no other library or module code lies between them.

    @param info set to the caller
    @param modules the names of the library modules whose frames are passed

    @return 0 if the caller was found, -1 if it is unknown
*/
DLLLOCAL int qore_get_caller_past_modules(QoreImmediateCallerInfo& info, const std::vector<std::string>& modules);

//! returns true if the code below the running code called it from the given frame through the given modules only
/** The walk of qore_get_caller_past_modules() from the immediate caller of the running code, past the frames of the
    library modules named in \a modules, must reach the frame numbered \a frame (counted from the bottom of the
    stack, as QoreImmediateCallerInfo::frame): every frame between them is then the code of one of those modules, and
    no other code (another module, a re-entry of any Program) lies between them.  The frames below a frame that is
    still on the stack do not change, so its number names it while the code above it runs.  Unlike
    qore_get_caller_past_modules(), a frame that is passed is not checked for a call of a closure or call reference
    that restricted code created: the caller must have checked the frames between the frame given and the code that
    it served when it found it, which this walk only binds the running code to.  It fails closed: false where the walk
    finds no caller

    @param modules the names of the library modules whose frames are passed
    @param frame the number of the frame

    @return true if the walk reaches that frame
*/
DLLLOCAL bool qore_is_called_past_modules_from(const std::vector<std::string>& modules, int64 frame);

//! Returns true if a sandbox context belongs to code that is not trusted (qore#8256)
/** Stricter than qore_sandbox_context_is_restricted(): also the context of code that a sandbox governs which trusts
    it with uncontrolled APIs, or that sandboxed code captured: the context is restricted
    (QoreSandboxContext::restricted), its origin had restricting functional-domain restrictions, its origin or the
    code that captured it was sandboxed, it records the Programs of sandboxed code, or a sandbox manager governs it.  The
    context of a system policy (only a policy manager, captured by code that is not sandboxed) is not
*/
DLLLOCAL bool qore_sandbox_context_is_untrusted(const QoreSandboxContext* ctx);

//! What the current thread runs for below the start of the thread or of the work that it runs (qore#8256)
/** The facts, not a decision: qore_get_immediate_caller() applies them only to an immediate caller that is not library
    module code, as its answer is per frame; a predicate about the whole chain of callers applies them to every frame
*/
struct QoreThreadOriginFacts {
    //! true if a sandbox context of the thread (of an operation or task that it continues, or the one that it inherited
    //! from the code that started it) is untrusted (qore_sandbox_context_is_untrusted())
    bool untrusted_context = false;
    //! true if such a context is also restricted (qore_sandbox_context_is_restricted(), the #7737 classification that
    //! counts only code that a restricting sandbox governs or that runs for restricted code), as opposed to a context
    //! that is only untrusted (code of a sandbox that trusts it with uncontrolled APIs, or that sandboxed code
    //! captured); implies \a untrusted_context; computed only on request (see qore_get_thread_origin_facts()), as no
    //! rule of the library uses it yet (qore#8257)
    bool restricted_context = false;
    //! the restricting functional-domain restrictions of the code that started the thread or submitted the work that
    //! it runs (ThreadData::thread_caller_restrictions)
    QoreParseOptions caller_restrictions;
    //! true if a context or the restrictions were left out because they belong to the code that loads library code
    //! whose initialization runs under the current module initialization barrier
    bool under_barrier = false;
};

//! Returns what the current thread runs for below the start of the thread or of its work (qore#8256)
/** @param with_restricted if true, QoreThreadOriginFacts::restricted_context is computed as well (the debug hooks
    that report the facts); false otherwise
*/
DLLLOCAL void qore_get_thread_origin_facts(QoreThreadOriginFacts& facts, bool with_restricted = false);

//! The caller Program of the code that submits work that runs later on another thread (qore#6852)
/** Captured where a thread is started (the \c background operator, q_start_thread()) or a task is submitted (a
    ThreadPool task), and applied where the work starts with QoreCallerProgramScope, so that the caller Program of the
    work is that of the code that submitted it
*/
class QoreCallerProgramCapture {
public:
    //! Captures the caller Program of the current thread
    DLLLOCAL QoreCallerProgramCapture();
    DLLLOCAL ~QoreCallerProgramCapture();

    //! Returns the caller Program, or nullptr if it was unknown
    DLLLOCAL QoreProgram* getProgram() const {
        return pgm;
    }

    //! Returns the ID of the caller Program, or QORE_NO_PROGRAM_ID if it was unknown
    DLLLOCAL qore_program_id_t getProgramId() const {
        return pgm_id;
    }

    DLLLOCAL QoreCallerProgramCapture(const QoreCallerProgramCapture&) = delete;
    DLLLOCAL QoreCallerProgramCapture& operator=(const QoreCallerProgramCapture&) = delete;

private:
    //! the caller Program, with a dependency reference, or nullptr
    QoreProgram* pgm = nullptr;
    qore_program_id_t pgm_id;
};

//! Applies a captured caller Program to the work that starts on the current thread while the object exists
/** The walk of qore_find_caller_program() ends at the program context helper current when the scope was set, with
    the captured caller Program
*/
class QoreCallerProgramScope {
public:
    //! Applies the capture, if any; the capture must remain valid while the scope is active
    DLLLOCAL QoreCallerProgramScope(const QoreCallerProgramCapture* capture);
    DLLLOCAL ~QoreCallerProgramScope();

    //! Restores the previous scope; must be called before the thread's data is destroyed
    DLLLOCAL void reset();

    //! Returns the capture
    DLLLOCAL const QoreCallerProgramCapture* getCapture() const {
        return capture;
    }

    //! Returns the program context helper current when the scope was set
    DLLLOCAL const ProgramThreadCountContextHelper* getContext() const {
        return ctx;
    }

    //! Returns the number of active QoreProgramContextHelper switches when the scope was set: those made before it
    //! while its program context helper was current are below it (see qore_get_immediate_caller(); qore#7302)
    DLLLOCAL size_t getProgramContextSaveCount() const {
        return pch_count;
    }

    DLLLOCAL QoreCallerProgramScope(const QoreCallerProgramScope&) = delete;
    DLLLOCAL QoreCallerProgramScope& operator=(const QoreCallerProgramScope&) = delete;

private:
    const QoreCallerProgramCapture* capture = nullptr;
    const ProgramThreadCountContextHelper* ctx = nullptr;
    const QoreCallerProgramScope* old_scope = nullptr;
    //! see getProgramContextSaveCount()
    size_t pch_count = 0;
    bool active = false;
};

//! Governs the current thread by an inherited or captured sandbox as its outermost caller while the object exists
class QoreInheritedSandboxHelper {
public:
    //! Applies the context, if any; the context must remain valid while the helper is active
    DLLLOCAL QoreInheritedSandboxHelper(const QoreSandboxContext* ctx);

    DLLLOCAL ~QoreInheritedSandboxHelper();

    //! Restores the previous context; must be called before the thread's data is destroyed
    DLLLOCAL void reset();

    DLLLOCAL QoreInheritedSandboxHelper(const QoreInheritedSandboxHelper&) = delete;
    DLLLOCAL QoreInheritedSandboxHelper& operator=(const QoreInheritedSandboxHelper&) = delete;

private:
    const QoreSandboxContext* old_ctx = nullptr;
    const QoreSandboxContext* old_start_ctx = nullptr;
    bool active = false;
    //! the context applied, if any
    const QoreSandboxContext* ctx;
    //! the thread's state before
    QoreLimitCallState saved;
};

//! Frees what OpenSSL keeps for the calling thread at the end of a thread of the library; fork() waits for it
/** To be called last, with no lock held; see "The end of a thread in OpenSSL" in design/fork-handlers.md
*/
DLLLOCAL void q_end_openssl_thread();

#ifdef DEBUG
//! The steps of an entry into another Program at which dbg_fail_next_program_entry() makes an allocation fail
enum qore_dbg_program_entry_site_e : int {
    //! after the thread's current Program is switched (ProgramThreadCountContextHelper::setOtherProgram())
    QDPES_SWITCH = 0,
    //! the allocation of the thread's local data in the Program (qore_program_private::setThreadVarData())
    QDPES_LOCAL_DATA = 1,
    //! the record of the Program in the thread's Program set (ThreadProgramData::saveProgram())
    QDPES_PROGRAM_SET = 2,
    //! the instantiation of the Program's top-level local variables for the thread (ThreadProgramData::saveProgram())
    QDPES_INSTANTIATION = 3,
    //! the instantiation of a top-level local variable after the first one (doTopLevelInstantiation())
    QDPES_INSTANTIATION_VAR = 4,
    //! the steps of the entry once the thread's context is switched (ProgramThreadCountContextHelper::enterSwitched())
    QDPES_SWITCHED = 5,
    //! after the Program's thread entry handler ran (ThreadEntryHandlerFrame::enterHandlers())
    QDPES_ENTRY_HANDLER = 6,
    //! the Program's thread exit handler (ThreadEntryHandlerFrame::exitHandlers())
    QDPES_EXIT_HANDLER = 7,
    //! the steps of the entry after the Program's entry handler ran (ProgramThreadCountContextHelper::enterSwitched())
    QDPES_ENTERED = 8,
};

//! Makes the next step of an entry into another Program at \a site throw std::bad_alloc; several sites can be armed,
//! each fails once; -1 disarms all of them
DLLLOCAL void qore_dbg_fail_next_program_entry(int site);
//! makes the push of the next record of a lent Program call that a call reference carries in the calling thread fail,
//! so that the call answers as for a borrower that is not known (qore#8782)
DLLLOCAL void qore_dbg_fail_next_carried_lent_record();
//! Holds the next background thread that releases its TID for up to \a ms milliseconds before it leaves
//! thread_counter, or until the static objects are destroyed (issue #6405)
DLLLOCAL void qore_dbg_hold_next_thread_finish(int ms);
//! Holds the calling background thread for up to \a ms milliseconds at its end, when its data has been released and
//! before it is deleted; waited for and released as the hold above
DLLLOCAL void qore_dbg_hold_thread_data_end(int ms);
//! Holds the calling background thread for up to \a ms milliseconds at its end, when it has released its TID; waited
//! for and released in the same way.  One thread at a time can have one of these holds
DLLLOCAL void qore_dbg_hold_thread_tid_released(int ms);
//! Holds the next background thread that ends for up to \a ms milliseconds in a thread-local destructor, after it
//! has returned from its thread function, or until the static objects are destroyed (issue #6412)
DLLLOCAL void qore_dbg_hold_next_thread_tls_exit(int ms);
//! Waits until a finishing background thread is held; returns false on timeout
DLLLOCAL bool qore_dbg_wait_thread_finish_held(int timeout_ms);
//! Holds the calling thread, which ends in OpenSSL, until fork() waits for its lock, or the signal thread does, for
//! whose end fork() waits first; for up to \a timeout_ms milliseconds
DLLLOCAL void qore_dbg_openssl_thread_end_hold(int timeout_ms);
//! Waits until the hold has ended; returns "fork" or "signal thread" for what ended it if the held thread had the lock
//! that both take, otherwise nullptr
DLLLOCAL const char* qore_dbg_openssl_thread_end_ended_by(int timeout_ms);
//! The signal thread comes to its end in OpenSSL: ends the hold of another thread, whose lock it waits for
DLLLOCAL void qore_dbg_openssl_signal_thread_ends();
//! Waits until a thread is held by qore_dbg_openssl_thread_end_hold(); returns false on timeout
DLLLOCAL bool qore_dbg_openssl_thread_end_wait_held(int timeout_ms);
//! Releases a thread that qore_dbg_hold_next_thread_tls_exit() holds, if it is held (qore#6433)
DLLLOCAL void qore_dbg_release_thread_finish_hold();
//! Holds the thread reaper for up to \a ms milliseconds where it is about to release the OS-thread count of the next
//! thread that it has joined (qore#9437)
DLLLOCAL void qore_dbg_hold_next_reaper_release(int ms);
//! Waits until the reaper is held by qore_dbg_hold_next_reaper_release(); returns false on timeout
DLLLOCAL bool qore_dbg_wait_reaper_release_held(int timeout_ms);
//! Holds ThreadPoolThread::worker() right after signaling stopCond->signal(), before end_thread_data() runs (qore#10250)
DLLLOCAL void qore_dbg_hold_thread_pool_worker_exit(bool hold);
//! Waits until at least one ThreadPoolThread::worker() is held by qore_dbg_hold_thread_pool_worker_exit()
DLLLOCAL bool qore_dbg_wait_thread_pool_worker_exit_held(int timeout_ms);
//! Releases the reaper that qore_dbg_hold_next_reaper_release() holds, if it is held, and returns when it continued
DLLLOCAL void qore_dbg_release_reaper_release_hold();
//! Waits until the background thread count (thread_counter) is at most \a count; returns false on timeout
/** A thread leaves the count when it has been joined (qore#6412), so a test can tell when a thread was joined
    (qore#6433)
*/
DLLLOCAL bool qore_dbg_wait_thread_counter_at_most(int count, int timeout_ms);
//! Waits until every native thread reaper that was started has named itself; returns false on timeout (qore#8598)
/** The reapers name themselves when they start, so that the library does not name another thread, which opens a
    file of the thread on Linux
*/
DLLLOCAL bool qore_dbg_wait_thread_reapers_named(int timeout_ms);
//! Holds the next thread that is started, before it registers, for up to \a ms milliseconds or until
//! qore_dbg_release_thread_start() (qore#6469)
DLLLOCAL void qore_dbg_hold_next_thread_start(int ms);
//! Waits until a starting thread is held; returns false on timeout
DLLLOCAL bool qore_dbg_wait_thread_start_held(int timeout_ms);
//! Releases the starting thread held, and waits until it has continued
DLLLOCAL void qore_dbg_release_thread_start();
//! Sets up a race of exit() with a thread of another runtime, for a test that calls exit() next (qore#8294)
/** @param race
    - 1: exit() decides first, held with the lock of the thread list, and a thread then registers with
      q_register_foreign_thread()
    - 2: as 1, but the thread reserves a TID with q_reserve_foreign_thread_id()
    - 3: a thread registers first, and is held before it returns, and exit() then decides
    - 4: a thread registers and reserves a TID after libc exit() has destroyed thread_list (in a static destructor)
    - 5: after the exit decision, a thread that is not registered runs the exit hooks (qore_run_exit_hooks())
    - 6: after the exit decision, a thread that is not registered deletes a QoreProgramHelper created here
    - 7: a thread is registered and held when exit() decides, which then ends the process with _Exit(); a second thread
      registers after the decision and is accepted
    - 8: exit() is called by the signal thread (the script's signal handler): it ends the process with _Exit(), and a
      thread registers after the decision and is accepted (<tt>exit race signal: rc=<n> tid=0 end=quick</tt>)
    @param timeout_ms the longest hold or wait

    A process-end callback writes the result to stdout when exit() runs (races 1 to 3: <tt>exit race: rc=<n>
    exiting=<0|1> end=<exit|quick></tt>, where \c rc is the result of the registration (0: accepted, -1: refused),
    \c exiting the value of q_libqore_exiting() that the thread read after the registration, and \c end whether
    exit() calls libc exit() (\c exit), which runs the static destructors, or ends the process with _Exit()
    (\c quick); races 5 and 6: <tt>exit race hooks: rc=<n> returned end=<..></tt>, <tt>exit race teardown: rc=<n>
    returned end=<..></tt>, where \c rc is the result of a registration of the thread; race 7: <tt>exit race quick:
    rc=<n> first=<n> end=<..></tt>); race 4 writes <tt>exit race late: register=<n> reserve=<n> destroyed=<0|1></tt> from a static
    destructor.  A race is set up once per process.

    @return 0 if the race is set up, -1 on an error (an invalid argument, a race set up already, or a failure)
*/
DLLLOCAL int qore_dbg_exit_registration_race(int race, int timeout_ms);

//! Returns true, and disarms the site, if the next step at \a site is armed to fail
DLLLOCAL bool qore_dbg_program_entry_fails(int site);

//! The steps of the start of a background thread at which dbg_fail_background_start() makes an allocation fail
//! (qore#8324)
enum qore_dbg_background_start_site_e : int {
    //! the creation of the thread's parameters (BGThreadParams) in the starting thread
    QDBSS_THREAD_PARAMS = 0,
    //! the instantiation of a parameter of the background helper in the new thread (BGThreadHelper::run())
    QDBSS_HELPER_PARAM = 1,
    //! the creation of the argument of a thread that the current thread starts with q_start_thread() or its variants
    QDBSS_THREAD_ARG = 2,
    //! a step of the creation of the object of a Future, such as the result of call_async(), in the current thread
    QDBSS_FUTURE_OBJECT = 3,
};

//! Makes a step of the next start of a background thread fail with std::bad_alloc (qore#8324)
/** The step is armed for the whole process: the next start of a background thread in any Program and thread takes
    it, so a test that arms it starts no other background thread meanwhile; QDBSS_THREAD_ARG and QDBSS_FUTURE_OBJECT
    are armed for the current thread only

    @param site the step (qore_dbg_background_start_site_e); -1 disarms all steps
    @param n for QDBSS_HELPER_PARAM, the parameter whose instantiation fails (1 for the first); for QDBSS_THREAD_ARG,
    the thread whose start fails (1 for the next one, also if it is 0); for QDBSS_FUTURE_OBJECT, the step that fails:
    1 (or 0) before the next object is made, 2 after it has taken the reference to its state
*/
DLLLOCAL void qore_dbg_fail_background_start(int site, int64 n);

//! Returns true, and disarms the step, if the creation of the parameters of the next background thread is armed to
//! fail
DLLLOCAL bool qore_dbg_background_thread_params_fail();

//! Returns true, and disarms the step, if the creation of the argument of the next thread that the current thread
//! starts with q_start_thread() or its variants is armed to fail
DLLLOCAL bool qore_dbg_thread_arg_fails();

//! Returns true, and disarms the step, if this step of the creation of the object of a Future is armed to fail in the
//! current thread; to be called once for each step
DLLLOCAL bool qore_dbg_future_object_fails();

//! Takes the parameter armed with qore_dbg_fail_background_start(QDBSS_HELPER_PARAM) and makes its instantiation in
//! the current thread fail; the instantiations of the thread's local variables are counted until
//! qore_dbg_disarm_local_var_instantiation_failure()
DLLLOCAL void qore_dbg_arm_background_param_failure();

//! Disarms the failure that qore_dbg_arm_background_param_failure() armed in the current thread, if it did not fail
DLLLOCAL void qore_dbg_disarm_local_var_instantiation_failure();

//! Returns the steps of the starts of background threads that the debug hook failed since the last call, and resets
//! the counts (qore#8324)
/** @param thread_params the creations of the parameters of a thread that failed
    @param local_param the instantiations of a parameter on the local variable stack that failed
    @param closure_param the instantiations of a parameter as a closure variable that failed
*/
DLLLOCAL void qore_dbg_take_background_start_failures(int64& thread_params, int64& local_param,
        int64& closure_param);

//! Makes the \a n-th instantiation of a local variable in the current thread from now on (1 for the next one) fail
//! with std::bad_alloc, as when the thread's local or closure variable stack cannot allocate a new block (qore#8447)
/** Counts the instantiations of local and closure-bound variables of the thread that take a value or none
    (LocalVar::instantiate()); \a n <= 0 disarms it
*/
DLLLOCAL void qore_dbg_fail_local_var_instantiation(int64 n);

//! Returns the instantiations of local variables that the debug hook failed in the current thread since the last
//! call, and resets the counts (qore#8447)
/** @param local the instantiations on the local variable stack that failed
    @param closure the instantiations of closure-bound variables that failed
*/
DLLLOCAL void qore_dbg_take_local_var_instantiation_failures(int64& local, int64& closure);

//! Returns the variables that frames left on the stacks of the current thread above their frame boundary since the
//! last call, which popping the boundary removed, and resets the counts (qore#8470)
/** @param local the variables left on the local variable stack
    @param closure the variables left on the closure variable stack
*/
DLLLOCAL void qore_dbg_take_frame_boundary_leftovers(int64& local, int64& closure);
#endif

//! Pops a sandbox policy barrier pushed with @ref qore_push_sandbox_policy_barrier()
DLLLOCAL void qore_pop_sandbox_policy_barrier();

DLLLOCAL void set_parse_file_info(QoreProgramLocation& loc);
DLLLOCAL const char* get_parse_code();
//! the method variant whose code is being parsed, or nullptr when the code being parsed is not a method's (qore#6843)
DLLLOCAL const AbstractQoreFunctionVariant* get_parse_code_variant();

DLLLOCAL const AbstractStatement* get_runtime_statement();

DLLLOCAL const QoreTypeInfo* parse_set_implicit_arg_type_info(const QoreTypeInfo* ti);
DLLLOCAL const QoreTypeInfo* parse_get_implicit_arg_type_info();
DLLLOCAL const QoreTypeInfo* parse_set_implicit_arg2_type_info(const QoreTypeInfo* ti);
DLLLOCAL const QoreTypeInfo* parse_get_implicit_arg2_type_info();

//! sets the number of operators that set the implicit arguments around the code that is parsed; returns the old number
DLLLOCAL unsigned parse_set_implicit_arg_ctx_depth(unsigned depth);

//! sets where the parse of a function or closure body notes that it reads the implicit arguments of its own call
DLLLOCAL bool* parse_set_function_reads_implicit_args(bool* reads);

//! notes that the code that is parsed reads the implicit arguments ($1, $$)
/** if no operator that sets them is around the code, they are the implicit arguments of the call of the function or
    closure that the code is the body of (qore#5805)
*/
DLLLOCAL void parse_note_implicit_arg_use();

DLLLOCAL QoreParseOptions parse_get_parse_options();
DLLLOCAL QoreParseOptions runtime_get_parse_options();
//! runtime_get_parse_options() with the current thread's data (qore_get_thread_data(); qore#5725)
DLLLOCAL QoreParseOptions runtime_get_parse_options(void* thread_data_ptr);

//! returns the runtime parse options with the restrictions that the code's Program has now (qore#9366)
/** the options of the running statement are those that the Program had when the statement was parsed; a restriction
    that was added to the Program afterwards (QoreProgram::setParseOptions()) is in the Program's own options, which
    the language's own checks of a call or access read as they are now.  Code that decides what its caller may do
    (reflection) must apply the same restrictions.  The restricting domains of \a pgm, the Program of the running code,
    are added to the options of the statement; the code of a library module runs in the module's own Program, so the
    restrictions of the Program that imports the module are not added to it.

    @param pgm the Program of the running code, or nullptr
*/
DLLLOCAL QoreParseOptions runtime_get_parse_options_current(const QoreProgram* pgm);

//! returns the Program that the thread runs in if it is also the call Program context and its parse options are the
//! thread's runtime parse options and those of \a rc, the thread's RuntimeConfig; nullptr otherwise
/** Then code of the Program runs without entering it again: a class without a constructor whose source Program it is
    constructs its objects without changing the thread's state (QoreImplicitConstructorProgramHelper, qore#7513)
*/
DLLLOCAL QoreProgram* runtime_get_program_with_current_options(const RuntimeConfig& rc);
//! returns the Program that the thread runs code of, if it is also the call context of the thread (no call of
//! another Program's code in progress), nullptr otherwise
/** The code of a class of the Program runs in it then without entering it again: the member initializers of a class
    (qore_class_private::memberInitInDeclaringPrograms()), which set the runtime options of their declarations
    themselves
*/
DLLLOCAL QoreProgram* runtime_get_current_call_program();
DLLLOCAL QoreParseOptions runtime_get_parse_options_stack(ExceptionSink* xsink, size_t n);

//! Returns the functional domains that the code that calls into library code on the current thread is restricted from
/** As qore_caller_restricts_domain() answers for each domain: the restricting parse options (\c PO_NO_*) of the calling
    code as seen through library code, with the domains that a host grant lends (a system-policy barrier or a method of
    a lent object) not counted; a trusted build (\c SandboxManager::createTrustedBuildCall()) stops the walk, so the
    code that calls it does not count.  Empty before the library is initialized and on a thread without Qore thread
    data (qore#7910)
*/
DLLLOCAL QoreParseOptions qore_get_caller_restricted_domains();

//! Returns true if the code that calls into library code is restricted from any of the given functional domains
//! (qore_caller_restricts_domain()), or if the code runs in the scope of a governed call whose governed Program is
//! restricted from one of them (qore#9727)
/** The scope of a governed call (SandboxManager::callGoverned() or callGovernedComposed()) is the call itself, and the
    work and objects captured in it (QoreSandboxContext::governed_restrictions): the current sandbox context of the
    thread, the context that it inherited, and its provenance frames.  For library code that evaluates input as code
    (\c DOM_EMBEDDED_LOGIC): the host's code in a governed call keeps its own domains, but the input that it evaluates
    there is the governed Program's.  A policy barrier or capability in the scope lends nothing of it
*/
DLLLOCAL bool qore_caller_or_governed_restricts_domain(int64 domain);

//! Returns true if the code running on the current thread is restricted from external information
/** The runtime parse options of the thread have @ref PO_NO_EXTERNAL_INFO (the code of a Program with the restriction,
    or module code that runs with the restrictions of such a caller), or the code runs for code with the restriction,
    by the rule of every check of the caller's domains (see qore_caller_restricts_domain()): library module code that
    such code calls, a thread or a continuation of work that it started.  Returns false on a thread without thread
    data.

    The locations of code (the \c file and \c source of exceptions and call stacks) are given to code with this
    restriction with the file names of the sources only, as the directories are the host's layout (see
    qore_path_file_name(), qore#7507).
*/
DLLLOCAL bool runtime_no_external_info();

//! Returns true if the code running on the current thread is trusted code, whose exceptions can name the paths of
//! the host (qore#9181)
/** Trusted code is the code of a library module's Program (qore_program_is_library_module(), also when its Program took
    the restriction from the restricted Program that loaded the module first; not a module that restricted code loaded
    from its own files, whose Program has the restriction), the code of a Program that is not restricted from external
    information by its own options (the host's code), a builtin that such code calls, and the methods of lent objects of
    the classes that such code declared, which run in the Program of their code.  When code restricted from external
    information receives an exception that trusted code raised, the paths of the host in its text are given by their
    file names only (see QoreException::makeExceptionObject()).  False for the code of a restricted Program and the
    builtins that it calls itself, whose errors name the paths that it gave.

    Decided also before a Program restricted from external information exists, as an error that a store keeps (a
    Future, a Queue) can reach restricted code that is created later
*/
DLLLOCAL bool qore_running_code_is_trusted();

//! Marks the C++ code of the library that runs on an async I/O thread, while the object exists (qore#9181)
/** The async I/O thread runs no Qore code of its own: the C++ steps of the operations, the refusals of their
    submissions and the controller's other errors are raised there for the code that submitted the operation, with
    text that is that code's own (its host names, paths and keys), as the errors that the C++ code of the library gives
    to a Promise are (QorePromise::setError()).  While the scope is active and no Program is current on the thread,
    qore_running_code_is_trusted() is false, so the exceptions raised there are not the host's
    (QoreException::host_origin) and their text is not scrubbed for a receiver restricted from external information;
    an exception raised again from the error of a store (a Queue that trusted code errored, for example) keeps the
    origin that the store recorded.  Each exception of a chain keeps its own origin.

    The steps of a C++ operation that runs them on a callback worker (SocketPollOperationBase::needsWorkerDispatch())
    are not covered: their errors are raised in the Program of the operation's object, and are the host's for an
    object of the host, so they are scrubbed for a receiver restricted from external information (more than needed,
    never less).
*/
class QoreAsyncIoLibraryTextScope {
public:
    DLLLOCAL QoreAsyncIoLibraryTextScope();
    DLLLOCAL ~QoreAsyncIoLibraryTextScope();

    QoreAsyncIoLibraryTextScope(const QoreAsyncIoLibraryTextScope&) = delete;
    QoreAsyncIoLibraryTextScope& operator=(const QoreAsyncIoLibraryTextScope&) = delete;

private:
    bool previous;
};

//! Returns true if the code running on the current thread is the code of a module whose code is trusted (qore#9181)
/** Where the receiving code is restricted from external information (runtime_no_external_info()), library code that
    runs for it gets the exceptions of trusted code with their full text in its own catch blocks, which its own logic
    can depend on; any other receiver (the restricted Program's own code, and the threads that deliver an exception to
    its callbacks with its restrictions) gets the paths of the host by their file names
*/
DLLLOCAL bool qore_running_code_is_library();

//! Returns the last component of \a path (the file name), without the directories
/** Both \c / and \c \\ separate components, wherever the path comes from (UNC paths included); separators at the
    end of the path are ignored.  A path without a separator is returned unchanged.
*/
DLLLOCAL std::string qore_path_file_name(const char* path);

//! Returns the absolute POSIX path folded lexically: without \c "." components, repeated separators or a separator at
//! the end, and with each \c ".." removing the component before it (none above the root), without any access to the
//! file system (qore#9181)
DLLLOCAL std::string qore_fold_path_lexically(const char* path, size_t len);

//! Gives the module loader's messages the form that the code requesting the load may be given (qore#7507)
/** The messages that the module loader builds (exception descriptions and arguments, warnings) name files of the host
    when the code that requests the load may know them; while one of these helpers is active for code restricted from
    external information (@ref PO_NO_EXTERNAL_INFO), and in every module load it makes in its scope (dependencies,
    child modules), they name each file without its directory (qore_msg_path()) and leave out the details that other
    subsystems give in text of their own (qore_msg_detail()), which can name files of the host.
*/
class QoreRestrictedMessageScopeHelper {
public:
    //! Starts a scope for messages restricted from external information if \a restricted
    /** A scope that is already active stays active
    */
    DLLLOCAL QoreRestrictedMessageScopeHelper(bool restricted);

    DLLLOCAL ~QoreRestrictedMessageScopeHelper();

private:
    bool old;
};

//! Returns true if the messages built on this thread are for code restricted from external information
DLLLOCAL bool qore_msg_restricted();

//! Returns true if the code that a module load, module command or module initialization is made for is restricted
//! from external information: the code running on the thread (see runtime_no_external_info()), the Program \a pgm
//! that the load is made for, if any, or the current Program, whose code is being parsed for a parse directive
DLLLOCAL bool qore_caller_no_external_info(const QoreProgram* pgm = nullptr);

//! Returns \a path for a message built for the code running on the thread, outside of a module load: its file name
//! only if the messages are restricted (qore_msg_restricted()) or that code is restricted from external information
//! (qore_caller_no_external_info()), valid in QCS_DEFAULT as qore_msg_path() gives it
DLLLOCAL std::string qore_caller_msg_path(const char* path, const QoreProgram* pgm = nullptr);

//! Returns \a path for a message: its file name only for code restricted from external information, and valid in
//! QCS_DEFAULT, the encoding of the message
/** A path that is valid in QCS_DEFAULT is given unchanged (whatever its length and characters, also \c '\\').  A path
    with a byte that is not valid in QCS_DEFAULT (ex: a file name of the host in another encoding) is escaped: each
    invalid byte is given as \c \\xNN and each \c '\\' as \c "\\\\" (so that a \c "\\xNN" in the path cannot be
    taken for an escaped byte), and the escaped form is cut after at most 256 bytes, followed by \c "..."

    @see QoreRestrictedMessageScopeHelper
*/
DLLLOCAL std::string qore_msg_path(const char* path);

//! Returns \a path for a message as qore_msg_path(const char*) gives its bytes: valid in QCS_DEFAULT
/** The bytes of the string are used unconverted, whatever its encoding, as they are the bytes that the operating
    system gets for the path: a non-ASCII character of a path in another encoding is given as the escaped bytes that
    name the file, as the name of a file of the host in another encoding is
*/
DLLLOCAL std::string qore_msg_path(const QoreString& path);

//! Returns \a text for a message, valid in QCS_DEFAULT: unchanged if valid, else escaped as qore_msg_path() escapes a
//! path, but never shortened to a file name
/** For text that is not a file-system path or that must be shown whole also to restricted code (a name that the code
    gave, a label that names a path or region): a time zone region, a class name, a source label
*/
DLLLOCAL std::string qore_msg_text(const char* text);

//! Returns \a text for a message, converted from its encoding to QCS_DEFAULT when possible, then as
//! qore_msg_text(const char*) gives it
DLLLOCAL std::string qore_msg_text(const QoreString& text);

//! Returns the host or connection target \a host for a connection or name resolution error, as qore_msg_text() gives
//! it, or \c "<masked>" if it can hold credentials (qore#8827)
/** A host with an '@', with a ':' that is not in an IPv6 address (with or without brackets), or with a '[' or a ']'
    that does not enclose an IPv6 address is masked: the compatibility reading of a URL (UrlParseMode::Compat) can take
    text of its user information, with a password, for the host (ex: \c "http://user:password:3128/" has the host
    \c "user:password", and \c "http://[user:x@password]:1/" the host \c "password]"); the client still connects to
    it, and only the message is masked.  A UNIX socket path (starting with \c "/") is given unchanged, unless it has an
    '@' or a ':' (ex: the host \c "/user:password" of \c "http:///user:password:80/p@x"), which is masked; the socket
    is still used (qore#9640).

    A host with a NUL character is masked too: a decoded \c "socket=" host can hold one, and a message or a check that
    reads the host as a C string would see only the text before it

    @note a caller that holds the host as a \c std::string or a QoreString passes it as one, never its \c c_str(),
    which ends at the first NUL character, so that the whole host is checked (qore#9640); the runner check
    \c examples/test/runner/test_msg_host_length.py enforces it
*/
DLLLOCAL std::string qore_msg_host_text(const char* host);

//! Returns the host \a host for a connection or name resolution error, as qore_msg_host_text(const char*) gives it,
//! with all of its \c size() bytes checked
DLLLOCAL std::string qore_msg_host_text(const std::string& host);

//! Returns the host \a host for a connection or name resolution error, as qore_msg_host_text(const char*) gives it,
//! with all of its \c size() bytes checked, converted from its encoding as qore_msg_text(const QoreString&) converts it
DLLLOCAL std::string qore_msg_host_text(const QoreString& host);

//! Returns true if qore_msg_host_text() masks the \a len bytes of \a host (qore#8827, qore#9640)
/** There is no form for a C string alone: a caller passes the length of the host that it holds (see
    qore_msg_host_text(const char*))
*/
DLLLOCAL bool qore_msg_host_masked(const char* host, size_t len);

//! Returns true if qore_msg_host_text() masks \a host, with all of its \c size() bytes (qore#9640)
DLLLOCAL bool qore_msg_host_masked(const std::string& host);

//! Returns true if qore_msg_host_text() masks \a host, with all of its \c size() bytes (qore#9640)
DLLLOCAL bool qore_msg_host_masked(const QoreString& host);

//! Returns a new string with \a path for a message, as qore_msg_path() gives it (unchanged if valid in QCS_DEFAULT)
DLLLOCAL QoreStringNode* qore_msg_path_node(const char* path);

//! Returns \a text, a detail of a message that another subsystem gave as text, or a note that it was left out
/** The text that the dynamic loader, the readers of module files and the checks of modules give is not built by the
    module loader and can name files of the host anywhere in it, so it is left out of the messages for code restricted
    from external information.

    @see QoreRestrictedMessageScopeHelper
*/
DLLLOCAL const char* qore_msg_detail(const char* text);

//! Returns true if a host directory that the code running on the thread did not give itself, such as the process's
//! current directory, is hidden from it: the messages are restricted (qore_msg_restricted()) or the code is restricted
//! from external information (qore_caller_no_external_info(); qore#7662)
/** The only predicate with the receiver rule of qore#7662 (qore#7039): it decides the form of a path returned to the
    code that gets it, which follows that code: the provenance frame that a builtin method's call applied for its
    receiver (an object that records the restrictions of the code that created it) does not count when it is the
    innermost one.  Every other check of the caller applies them (the creator rule), also the ones that decide only a
    form (the locations of a call stack or an exception, the denials of a filesystem policy), which give the restricted
    form then (fail closed).  A new predicate follows the creator rule unless it is added to the receiver rule here and
    in the sandboxing manual (sandbox_fs_dir_cwd)
*/
DLLLOCAL bool qore_caller_no_host_dirs();

//! Returns \a path relative to the host directory \a base, a directory that the code did not give itself (qore#7662)
/** Both paths are absolute; \c "." and \c ".." components are folded first.  The result is \c "." for \a base itself,
    starts with \c "./" for a path below it and with \c ".." otherwise, as relative results of Util::normalize_dir()
    for code restricted from external information do (qore#7586); a path that is not absolute is returned unchanged.
*/
DLLLOCAL std::string qore_path_relative_to_base(const char* path, const std::string& base);

//! Gives the canonical form \a canon of the path \a arg that the code running on the thread gave the form for that
//! code (realpath(); qore#7662)
/** For code that is not given host directories that it did not give itself (qore_caller_no_host_dirs()), the result
    is made relative to the process's current directory (qore_path_relative_to_base()) if \a arg is relative, or if
    resolving the absolute path \a arg reached more of the current directory than \a arg names (a link to it, such as
    \c "/proc/self/cwd"); otherwise it is left as it is.

    @return 0 for OK, -1 if an exception has been raised (the current directory cannot be read: no host path is given)
*/
DLLLOCAL int qore_canonical_path_for_caller(const char* arg, QoreString& canon, ExceptionSink* xsink);

//! Names the paths that derive from a host directory that the code did not give itself (the process's current
//! directory that a Dir object starts in) relative to it in the messages built in its scope (qore#7662)
/** While the scope is active, qore_msg_path() gives absolute paths relative to the base directory
    (qore_path_relative_to_base()), unless a scope of QoreRestrictedMessageScopeHelper gives them without
    their directories.  It is active only if the base is not empty and the code running on the thread does not get
    host directories that it did not give itself (qore_caller_no_host_dirs()); it is set up only for operations on
    paths that derive from the base, never for an absolute path that the code gave.
*/
class QoreHostDirBaseMessageScopeHelper {
public:
    //! Starts the scope with the given base directory, if it is not empty and the code is restricted
    DLLLOCAL QoreHostDirBaseMessageScopeHelper(std::string base);

    DLLLOCAL ~QoreHostDirBaseMessageScopeHelper();

    QoreHostDirBaseMessageScopeHelper(const QoreHostDirBaseMessageScopeHelper&) = delete;
    QoreHostDirBaseMessageScopeHelper& operator=(const QoreHostDirBaseMessageScopeHelper&) = delete;

private:
    std::string base;
    const std::string* old;
};

DLLLOCAL bool parse_check_parse_option(const QoreParseOptions& o);
//! Records that the code being parsed uses functionality that the given restriction forbids, and returns true if the
//! restriction is set
/** The use is recorded in the functional domain of the Program (see qore_program_private::parseAddDomain()), as for
    a call of a builtin function, so that an AOT image of the code records it as well, and a module that uses the
    functionality is refused when it is imported into a Program that restricts it
*/
DLLLOCAL bool parse_check_restriction(const QoreParseOptions& o);
DLLLOCAL bool runtime_check_parse_option(const QoreParseOptions& o);

//! Returns true: the code that runs as compiled code (IR, JIT, AOT) always has negative offsets
/** Only %modern code is compiled (IR lowering and AOT refuse code with legacy tokens), %modern implies
    PO_NEGATIVE_OFFSETS and refuses %no-negative-offsets, a module parse option mask cannot strip it, and compiled code
    runs with its own parse options, also when legacy code calls it; so where compiled code checks the option it
    always holds, and the run-time lookup is not made.  A debug build asserts it, so that a change that breaks the
    guarantee fails in the debug tests (compatibility options refused under %modern: qore#5682)
*/
static inline bool qore_compiled_code_negative_offsets() {
    assert(runtime_check_parse_option(PO_NEGATIVE_OFFSETS));
    return true;
}

//! Returns true: the code that runs as compiled code (IR, JIT, AOT) always has strict arguments
/** %modern implies PO_STRICT_ARGS; code after %loose-args is not %modern and is not compiled, and compiled code runs
    with its own parse options, also when legacy %loose-args code calls it (see
    qore_compiled_code_negative_offsets()).  A debug build asserts it
*/
static inline bool qore_compiled_code_strict_args() {
    assert(runtime_check_parse_option(PO_STRICT_ARGS));
    return true;
}

//! Sets the runtime parse options to those of AOT-compiled code while the code is loaded
/** When code is parsed from source, the parser binds calls to their variants and checks each builtin variant's
    functional domain against the parse options of the code being parsed.  Code loaded from an AOT image is not
    parsed: the loader resolves those variants instead, through QoreFunction::runtimeFindVariant(), which checks them
    against the thread's runtime parse options.  The loader runs wherever the load was triggered - a %requires,
    load_module(), Program::loadModule(), or the first call of a function whose context is built lazily - so without
    this helper the image's code would be checked against the options of the code that happened to trigger the load,
    including the restrictions that RuntimeParseOptionsOverrideHelper imposes on code running in a restricted
    Program.

    This helper sets the runtime parse options to the given options of the code being loaded and suspends any such
    override for its lifetime, which makes load-time resolution what parse-time resolution is for the same source.
    It must only be used around the loading of AOT-compiled code (deserialization, slot-map context construction and
    module initialization, including the constant initializers of compiled modules and scripts, eager or run when a
    constant is first read: qore#6189, and those of source code, evaluated when the declaring code is committed or
    when a constant is first read: qore#6205), never around the evaluation of code on behalf of a caller: a variant resolved
    when code is evaluated is checked against the options in effect for that evaluation, including the restrictions
    of the Program it runs in.  Trusted build calls (SandboxManager::createTrustedBuildCall()) use the separate
    QoreTrustedBuildParseOptionsHelper below instead.
*/
class LoadTimeParseOptionsHelper {
public:
    //! sets the runtime parse options to \a po and suspends any runtime parse options override
    DLLLOCAL LoadTimeParseOptionsHelper(const QoreParseOptions& po);
    //! restores the runtime parse options and override
    DLLLOCAL ~LoadTimeParseOptionsHelper();

    DLLLOCAL LoadTimeParseOptionsHelper(const LoadTimeParseOptionsHelper&) = delete;
    DLLLOCAL LoadTimeParseOptionsHelper& operator=(const LoadTimeParseOptionsHelper&) = delete;

private:
    QoreParseOptions old_po;
    QoreParseOptions old_mask;
    QoreParseOptions old_value;
    bool old_replace;
    QoreParseOptions old_caller_restrictions;
    uint64_t old_caller_restrictions_gen;
    const QoreProgram* old_module_pgm;
    qore_program_id_t old_app_pgm_id;
    bool old_sandboxed;
    bool old_reflection_app;
    const QoreProgram* old_override_pgm;
    const QoreProgram* old_code_pgm;
};

//! Suspends an outer caller's runtime parse options override for the duration of a trusted build
/** Used only in SandboxBoundCallReference::callElevated() when entering a trusted build capability
    (SandboxManager::createTrustedBuildCall(), paired with QoreModuleInitSandboxBarrierHelper(QoreTrustedBuildTag)).
    Unlike LoadTimeParseOptionsHelper (which is restricted to AOT loading and module initialization), this helper
    explicitly governs the body of a trusted build:
    - A trusted build runs for the Program that registered the capability (@p trusted_program), not for the outer
      caller's sandbox, application or module-call parse options override; its arguments and parameter conversions
      run before callElevated() under the caller's own sandbox and parse options.
    - Sandboxed code cannot reach this helper by its own choice: SandboxManager::createTrustedBuildCall() refuses
      creation whenever a restricting sandbox governs the creator, the creator is restricted, or the callback has
      restricted provenance or belongs to a restricted Program.
    - Caller code invoked by the trusted build restores its own restrictions on entry: caller closures and user-class
      methods enter the caller's Program (setting td->runtime_po_state.po and RuntimeConfig::po to the caller Program's
      parse options with override_mask clear, setting current_pgm to the caller Program for its application ID, and
      re-enabling runtime_module_call_inherits_caller_restrictions() for sandboxed caller code calling modules);
      sandboxed closures and objects push QoreSandboxProvenanceHelper above the build barrier; builtin call references
      created by restricted code check their captured creator parse options; and tasks or threads started with a
      caller closure re-enter the caller's Program and push its provenance when invoking that closure.
    - The destructor restores every saved field of td->runtime_po_state on both normal return and exception unwind.
*/
class QoreTrustedBuildParseOptionsHelper {
public:
    //! sets td->runtime_po_state.po to the parse options of @p trusted_program and suspends any caller override
    DLLLOCAL explicit QoreTrustedBuildParseOptionsHelper(const QoreProgram& trusted_program);
    //! restores the outer caller's runtime parse options and override
    DLLLOCAL ~QoreTrustedBuildParseOptionsHelper();

    DLLLOCAL QoreTrustedBuildParseOptionsHelper(const QoreTrustedBuildParseOptionsHelper&) = delete;
    DLLLOCAL QoreTrustedBuildParseOptionsHelper& operator=(const QoreTrustedBuildParseOptionsHelper&) = delete;

private:
    QoreParseOptions old_po;
    QoreParseOptions old_mask;
    QoreParseOptions old_value;
    bool old_replace;
    QoreParseOptions old_caller_restrictions;
    uint64_t old_caller_restrictions_gen;
    const QoreProgram* old_module_pgm;
    qore_program_id_t old_app_pgm_id;
    bool old_sandboxed;
    bool old_reflection_app;
    const QoreProgram* old_override_pgm;
    const QoreProgram* old_code_pgm;
};

class RuntimeConfig;

//! Sets the parse options with which a value declared in source is evaluated: those of its declaration
/** The initializer of a constant (qore#6189, qore#6205) and the value of an enum member (qore#9207) are evaluated with
    the parse options of the code that declares them, not with those of the code that triggers the evaluation (the
    code that parses or loads the declaring code); any override of that code is suspended.  Both the thread's options
    (LoadTimeParseOptionsHelper) and those of the thread-local RuntimeConfig, which the AST interpreter reads, are set.
*/
class SourceValueInitParseOptionsHelper {
public:
    DLLLOCAL SourceValueInitParseOptionsHelper(const QoreParseOptions& po);
    DLLLOCAL ~SourceValueInitParseOptionsHelper();

    SourceValueInitParseOptionsHelper(const SourceValueInitParseOptionsHelper&) = delete;
    SourceValueInitParseOptionsHelper& operator=(const SourceValueInitParseOptionsHelper&) = delete;

private:
    LoadTimeParseOptionsHelper init_po;
    RuntimeConfig& rc;
    QoreParseOptions old_rc_po;
};

//! Makes the next call on the current thread a call made through a call reference
/** A call reference runs with the permissions of the context that created it, like a closure: the functional domains
    declared on a user function or method in Qore source (\c [dom=...]) are checked against the effective parse
    options of the context that created the reference value, not against the code that calls the reference.  The call
    with the reference's arguments takes the marker (runtime_take_call_reference_call()); a call with other arguments,
    such as one in an argument expression, does not.  A path that passes other arguments to the reference's call
    leaves the marker, and the call is then checked against its caller, the stricter check.  The helper restores the
    previous state when the reference's call returns.
*/
class RuntimeConfig;

//! The context that created a call reference value: its effective parse options and the decision on its code
/** See ResolvedCallReferenceNodeIntern::captureCreatorParseOptions(), which takes one decision on the code creating the
    reference (runtime_caller_code_program()) and derives \c po from it.  A reference that module code creates while it
    runs with the restrictions of a sandboxed caller runs with the domains that its module declares
    (qore_relieve_module_declared_domains(), qore#8523): \c po has that relief, \c class_po does not.  The restriction
    classes of an uncontrolled API are checked against \c class_po: a class that the module declares does not lift
    the class that the caller imposes (qore#7832), also through a reference that the module hands out.

    The run-time variant search of a call through the reference gets the creator explicitly
    (qore_get_variant_denied_domains_intern()); any other check passes none, and gets no relief for a creator.
*/
struct QoreCallRefCreatorOptions {
    //! the options that the functional domains of a call through the reference are checked against
    QoreParseOptions po;
    //! the options before the relief of \c po; the same as \c po if no relief applied
    QoreParseOptions class_po;
    //! the code that created the reference, decided when it was created (runtime_caller_code_program())
    /** A call of a builtin call reference that runs in the Program of a library module that declares functional
        domains lifts only the domains that this decision read, and only if it decided the creator to be the module's
        own code (qore#8553, qore#9013).  Its Program is only compared by address, never used: the relief compares it
        with the Program that the call runs in; where that is the reference's Program, or its object's, the reference
        keeps it from before its creation was decided (QoreProgram::depRef()), so no other Program can have that
        address then; where the call runs in the caller's Program (a pseudo-method or builtin-method reference), the
        calling code's Program is the Program of the call or null, and the creator's relief, which applies only when
        the calling code has a Program other than the Program of the call, cannot apply;
        the fast-path predicate (ResolvedCallReferenceNodeIntern::creatorContextIsCurrent()) also compares it with the
        Program of the code running, together with the domains, where a match with a Program that took the address of
        a deleted one takes the fast path, which relieves the call only by the decision on the code running, as the
        generic path then does
    */
    QoreCallerCode code;
    //! the Program that a reference to a method of an object was created in, whatever its code; nullptr if there was
    //! none, and for the other references (qore#9565)
    /** A builtin method that a call of the reference runs creates the objects that it returns for the code of this
        Program, see QoreReceiverCallerCreationScope.  Not \c code, which has no Program for code that is not a
        module's own.  The reference holds it with a weak reference (QoreProgram::depRef()), as a closure does: the
        Program can be deleted, but not freed; see ResolvedCallReferenceNodeIntern::captureCreatorView()
    */
    QoreProgram* creator_pgm = nullptr;
    //! the object of the code that created the reference, held with a weak reference (QoreObject::tRef()), or nullptr
    //! if that code has none; set only with \c creator_pgm (qore#9565)
    QoreObject* creator_self = nullptr;

    //! compares the options only, not \c code, \c creator_pgm or \c creator_self
    /** The fast-path predicate compares \c code itself, and only when the decision read domains
        (ResolvedCallReferenceNodeIntern::creatorContextIsCurrent()): a decision that read none relieves nothing
    */
    DLLLOCAL bool operator==(const QoreCallRefCreatorOptions& o) const {
        return po == o.po && class_po == o.class_po;
    }
};

class QoreCallReferenceCallHelper {
public:
    //! marks the next call on the thread of \a rc with the given arguments as the call of a call reference created
    //! with \a creator
    /** if \a creator is nullptr (a reference that its own code calls in place), nothing is marked; the call is
        marked as one that library code makes for other code if library code calls a reference that the code of
        a library module did not create (\a creator_library; qore#9172), or if the call of such a reference runs with
        the call Program context of a library module, \a call_pgm (a function reference that builtin code made in a
        library's Program)
    */
    DLLLOCAL QoreCallReferenceCallHelper(RuntimeConfig& rc, const QoreListNode* args,
            const QoreCallRefCreatorOptions* creator, bool creator_library,
            const QoreProgram* call_pgm = nullptr);
    DLLLOCAL ~QoreCallReferenceCallHelper();

    QoreCallReferenceCallHelper(const QoreCallReferenceCallHelper&) = delete;
    QoreCallReferenceCallHelper& operator=(const QoreCallReferenceCallHelper&) = delete;

private:
    RuntimeConfig* rc = nullptr;
    const QoreCallRefCreatorOptions* old_creator = nullptr;
    const QoreListNode* old_args = nullptr;
    bool old_foreign = false;
};

//! Hides the pending call of a call reference while the arguments of that call are evaluated
/** Calls made while the arguments are evaluated are not the reference's call; afterwards the pending call is for the
    evaluated arguments (see evaluated())
*/
class QoreCallReferenceArgEvalHelper {
public:
    //! hides the pending call on the thread of \a rc while \a args are evaluated
    DLLLOCAL QoreCallReferenceArgEvalHelper(RuntimeConfig& rc, const QoreListNode* args);
    //! restores the pending call
    DLLLOCAL ~QoreCallReferenceArgEvalHelper();

    //! the call is made with \a evaluated_args instead of the arguments given to the constructor
    DLLLOCAL void evaluated(const QoreListNode* evaluated_args);

    QoreCallReferenceArgEvalHelper(const QoreCallReferenceArgEvalHelper&) = delete;
    QoreCallReferenceArgEvalHelper& operator=(const QoreCallReferenceArgEvalHelper&) = delete;

private:
    RuntimeConfig& rc;
    const QoreCallRefCreatorOptions* saved_creator;
    const QoreListNode* saved_args;
    const QoreListNode* args;
    bool saved_foreign;
};

//! Makes the next user call on the current thread a call made on behalf of another Program
/** For a callback that the runtime makes for a Program from a thread running the code of another Program, such as
    the callbacks of a debugger, which run while the debugged code is stopped: the callback is not a call made by the
    code running on the thread, so it does not run with the restrictions of that code but with the options of the
    Program that it is made for (see runtime_take_call_caller_parse_options()).  The runtime parse options are set
    to the options of that Program, and any runtime parse options override of the code running on the thread is
    suspended, as by LoadTimeParseOptionsHelper.  No Program context is entered, so the frames that the callback sees
    on the thread are those of the code running on it.
*/
class QoreCallbackCallerHelper {
public:
    //! makes the next user call a call made on behalf of \a caller, which must not be nullptr
    DLLLOCAL QoreCallbackCallerHelper(const QoreProgram* caller);
    DLLLOCAL ~QoreCallbackCallerHelper();

    DLLLOCAL QoreCallbackCallerHelper(const QoreCallbackCallerHelper&) = delete;
    DLLLOCAL QoreCallbackCallerHelper& operator=(const QoreCallbackCallerHelper&) = delete;

private:
    //! sets the caller's options and suspends any override of the code running on the thread
    LoadTimeParseOptionsHelper po;
    const QoreProgram* old_caller_pgm;
    const QoreProgram* old_from_pgm;
};

//! the options that module code takes from its own Program (see get_module_own_access_parse_options())
static constexpr int64 QORE_MODULE_OWN_ACCESS_OPTIONS = PO_NO_NETWORK | PO_NO_FILESYSTEM;

//! the runtime parse options override of a call; see qore_set_user_call_runtime_po_override()
struct QoreCallParseOptionsOverride {
    //! the options that the override covers
    QoreParseOptions mask;
    //! the value of the options that the override covers
    QoreParseOptions value;
    //! the options of \a mask whose value is that of the override only
    /** The override adds its restrictions to those of the code that makes the call; the options given here take the
        override's value instead, also when the code that made the call has them: module code takes its network
        and filesystem options from its own Program (see get_module_own_access_parse_options())
    */
    QoreParseOptions replace;
    //! the restrictions that module code inherits from its caller (see runtime_get_own_program_state_parse_options())
    QoreParseOptions caller_restrictions;
    //! the Program of the module whose code inherits \a caller_restrictions, or nullptr
    const QoreProgram* module_pgm = nullptr;
    //! the ID of the application Program that the module code (or reflection call) runs for, or 0 for no application
    /** Recorded when \a module_pgm is set, when \a sandboxed and \a override_pgm are set, or when \a reflection_app
        is set; 0 on a thread started by module code (QoreThreadRuntimeParseOptions::captureForThread())
    */
    qore_program_id_t app_pgm_id = 0;
    //! true if the module code runs for a sandboxed caller (see runtime_module_call_inherits_caller_restrictions())
    /** Set whether or not the caller has restrictions that the module does not have: the module code that the code
        calls runs with the caller's restrictions in any case
    */
    bool sandboxed = false;
    //! true if \a app_pgm_id is the application of a sandboxed caller that a call through the reflection API keeps
    //! without the state of a call of module code (see QoreRuntimePoState::reflection_app; qore#8682)
    bool reflection_app = false;
    //! the Program of the module whose code the override is for, or nullptr if it is not the override of a call of
    //! module code (see qore_get_module_call_runtime_po_override())
    /** A call of module code by code of the same module keeps the override, as it is the override that the call
        would set (see runtime_module_call_override_in_effect())
    */
    const QoreProgram* override_pgm = nullptr;
    //! the data of the current thread if the override was computed with it, or nullptr; it is then set with it
    ThreadData* td = nullptr;
    //! the Program that compiled the code, when it is not the Program that the code runs in, or nullptr (see
    //! QoreRuntimePoState::code_pgm); module code that such code calls keeps it (qore#7202)
    const QoreProgram* code_pgm = nullptr;
};

//! Returns the Program that compiled the nearest code on the stack that is not a module's, when that code runs in
//! another Program, or nullptr (QoreRuntimePoState::code_pgm; qore#7202)
DLLLOCAL const QoreProgram* runtime_get_foreign_code_program(ThreadData* td);

//! returns the code making a call that runs in \a pgm: \a pgm with the domains that its module declares, or no Program
//! if \a pgm is the Program of a library module that declares functional domains and the code running is not the
//! module's own (qore#8634)
/** For the checks of the functional domains of a call that take the Program of the calling code from the current
    Program rather than from runtime_take_call_caller_parse_options() or runtime_get_call_caller_parse_options()
    (variants found by argument types, variants fixed by the caller, the variants listed for a call), as those
    functions decide it: the domains that the module declares relieve only its own code (see
    qore_relieve_module_declared_domains()); no Program gives no relief (fails closed)
*/
DLLLOCAL QoreCallerCode runtime_caller_code_program(const QoreProgram* pgm);
//! as runtime_caller_code_program(const QoreProgram*), with the data of the current thread (\a td)
DLLLOCAL QoreCallerCode runtime_caller_code_program(const ThreadData* td, const QoreProgram* pgm);

//! Returns true if the code running now is the own code of the library module Program \a lib_pgm (qore#8634)
/** Decided as the library relief of uncontrolled APIs decides it (qore#7832), failing closed: the options in effect
    must be those of a call of the module's code (an override set for \a lib_pgm) or, without an override, those of
    \a lib_pgm running its code; and code compiled in another Program that runs in it (the foreign-code marker,
    QoreRuntimePoState::code_pgm, qore#7202) is not the module's, unless the call is of the module's own code, which
    keeps the marker of its foreign caller with the override that it sets for the module's Program
    (QoreRuntimePoState::override_pgm).  False without thread data.  Decided with the thread's state as it is when
    the options of the code making a call are taken (runtime_take_call_caller_parse_options()), not after the call has
    entered another Program or set its override
*/
DLLLOCAL bool runtime_runs_library_own_code(const QoreProgram* lib_pgm);
//! as runtime_runs_library_own_code(const QoreProgram*), with the data of the current thread
DLLLOCAL bool runtime_runs_library_own_code(const ThreadData* td, const QoreProgram* lib_pgm);

//! Returns the Program that compiled the nearest code on the stack that is not a module's when that code runs in
//! another Program and counts as the calling code (no module initialization barrier hides it), or nullptr (qore#7202)
/** The trust tests of the calling code that look at the current Program (sandboxed or restricted code) look at this
    Program too: such code is never the code of the Program that it runs in
*/
DLLLOCAL const QoreProgram* qore_foreign_calling_code_program();

//! Returns true if the runtime parse options override of the thread is the one set for a call of the code of the given
//! module Program (see QoreCallParseOptionsOverride::override_pgm)
/** Module code that calls code of its own module from the module's Program then keeps the override: the override
    that the call would set is the same, as the caller's options already have the module's options and the caller's
    restrictions that it inherits, and the module code runs for the same application and sandbox
*/
DLLLOCAL bool runtime_module_call_override_in_effect(const QoreProgram* module_pgm);

//! runtime_module_call_override_in_effect() for the data of the current thread, \a td
DLLLOCAL bool runtime_module_call_override_in_effect(ThreadData* td, const QoreProgram* module_pgm);

//! Makes the options that module code takes from its own Program (QORE_MODULE_OWN_ACCESS_OPTIONS) those of the code
//! again while a call enters a Program that is not a module's from another Program (qore#8053)
/** The override of module code gives the options of QORE_MODULE_OWN_ACCESS_OPTIONS the value of the module's Program
    (QoreRuntimePoState::override_replace) whatever options it is applied to.  A call that module code makes to a
    method of a class of another Program that is not a module's (a builtin method of a class that the Program owns,
    directly or through a call reference) enters that Program and runs with its options, which must keep their
    restrictions of those options: the call is decided against them as when code that is not module code makes it.
    The override is kept otherwise, so that its other options only narrow those of the Program; user code that the
    call runs sets the override of its own code as before (qore_set_user_call_runtime_po_override()).

    Called before the parse options of the entered Program are set (swap_runtime_parse_options()), which applies the
    override to them.

    @return true if the override replaced those options; runtime_resume_module_own_access_override() must then be
    called when the call leaves the Program, after its runtime parse options have been restored
*/
DLLLOCAL bool runtime_suspend_module_own_access_override();

//! Restores the replacement of the options that module code takes from its own Program that
//! runtime_suspend_module_own_access_override() suspended
DLLLOCAL void runtime_resume_module_own_access_override();

//! Suspends the replacement of the options that module code takes from its own Program while in scope
/** For a decision made against the options of a Program that is not a module's without entering it, which must keep
    its restrictions of those options as a call that enters it does (runtime_suspend_module_own_access_override();
    qore#8026): runtime_get_effective_parse_options_for() then applies the override to its options without replacing
    them.  The runtime parse options of the thread are not recomputed, so no other override may be set while it is
    in scope.
*/
class RuntimeModuleOwnAccessSuspendHelper {
public:
    DLLLOCAL RuntimeModuleOwnAccessSuspendHelper() : suspended(runtime_suspend_module_own_access_override()) {
    }

    DLLLOCAL ~RuntimeModuleOwnAccessSuspendHelper() {
        if (suspended) {
            runtime_resume_module_own_access_override();
        }
    }

    DLLLOCAL RuntimeModuleOwnAccessSuspendHelper(const RuntimeModuleOwnAccessSuspendHelper&) = delete;
    DLLLOCAL RuntimeModuleOwnAccessSuspendHelper& operator=(const RuntimeModuleOwnAccessSuspendHelper&) = delete;

private:
    //! true if the replacement was in effect and is restored when the helper goes out of scope
    const bool suspended;
};

//! The run-time parse options of a thread and the override that they were computed with (ThreadData)
/** Declared here, so that RuntimeParseOptionsOverrideHelper restores it inline in every build: it runs on every call
    of a user variant (qore#6446).  The members other than the parse options have no initializers, so that the copy
    that the helper saves is not initialized on every call: a value-initialized struct (\c QoreRuntimePoState()) has
    them zero
*/
struct QoreRuntimePoState {
    //! the run-time parse options of the thread, with the override applied
    QoreParseOptions po;
    QoreParseOptions override_mask;
    QoreParseOptions override_value;
    //! the restrictions that the code of module_pgm inherits from its caller
    /** see runtime_get_own_program_state_parse_options()
    */
    QoreParseOptions caller_restrictions;
    //! the generation of caller_restrictions: changed each time they are set, restored with them (qore#6844, see
    //! ThreadData::GrantSnapshot)
    uint64_t caller_restrictions_gen;
    //! the Program of the module whose code runs with caller_restrictions, or nullptr
    const QoreProgram* module_pgm;
    //! the ID of the application Program that the module code or reflection call runs for (0 for no application)
    qore_program_id_t app_pgm_id;
    //! true while module code runs for a sandboxed caller; see QoreCallParseOptionsOverride::sandboxed
    bool sandboxed;
    //! true if the options of QORE_MODULE_OWN_ACCESS_OPTIONS in override_mask have the value of the override, not
    //! also that of the code (see QoreCallParseOptionsOverride::replace, which is either none of them or these)
    /** A flag rather than the options themselves, so that the state that every call of user code saves and restores
        stays small (tools/stack-usage-budgets.txt)
    */
    bool override_replace;
    //! true while app_pgm_id is the application of a sandboxed caller that a call through the reflection API keeps
    //! without the state of a call of module code (qore#8682)
    /** A reflection call into another Program clears module_pgm and override_pgm, which lift the module's own options
        and its declared domains, and keeps the caller's application (RuntimeParseOptionsOverrideHelper::
        setReflectionCall(), qore#8670); the application is passed on to the module code that the call runs, as a
        call method of the Program object passes it on with that state (runtime_get_module_call_app_id(),
        runtime_get_sandboxed_call_app_id()).  Cleared by the call of any other code, as the rest of the state is;
        kept in the space of the flags above (tools/stack-usage-budgets.txt)
    */
    bool reflection_app;
    //! the module Program whose code the override was set for; see QoreCallParseOptionsOverride::override_pgm
    const QoreProgram* override_pgm;
    //! the Program that compiled the nearest code on the stack that is not a module's, when that code runs in another
    //! Program, or nullptr (qore#7202)
    /** Code compiled in one Program that runs in another Program is never the code of the Program it runs in: the
        checks of the calling code count the restrictions of this Program (qore_get_caller_domain_restrictions(), the
        terminal check, the trust tests of the calling code), its sandbox governs the code as if it ran in it
        (visit_thread_sandbox_stack()), and it makes the code sandboxed code if it is sandboxed.  Set by the call of
        such code (qore_set_user_call_runtime_po_override_slow()), kept by the calls of module code that it makes, and
        cleared by the call of any other code that is not a module's, as the rest of the state is.

        It stays allocated while the state names it: the variant of the code holds a dependency reference to it while
        the code runs (UserVariantBase::setProgram()), the saved copies of the state (RuntimeParseOptionsOverrideHelper,
        LoadTimeParseOptionsHelper) are restored before the calls that set it return, a host grant records only the
        generation of the state, and a capture of the state that outlives the call takes a dependency reference
        (QoreThreadRuntimeParseOptions::refPrograms())
    */
    const QoreProgram* code_pgm;

    //! returns true if no runtime parse options override or foreign-code state is active
    DLLLOCAL bool isCleared() const {
        return !override_mask && !override_value && !caller_restrictions && !caller_restrictions_gen
            && !module_pgm && !app_pgm_id && !sandboxed && !override_replace && !reflection_app && !override_pgm
            && !code_pgm;
    }
};

class RuntimeParseOptionsOverrideHelper {
public:
    //! sets no override; see set()
    DLLLOCAL RuntimeParseOptionsOverrideHelper() = default;
    //! sets an override that inherits no caller restrictions
    DLLLOCAL RuntimeParseOptionsOverrideHelper(const QoreParseOptions& mask, const QoreParseOptions& value);
    //! sets the override of a call
    DLLLOCAL RuntimeParseOptionsOverrideHelper(const QoreCallParseOptionsOverride& o);

    //! restores the override that was in effect when the override was set, if it was set
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~RuntimeParseOptionsOverrideHelper() {
        if (state) {
            restore();
        }
    }

    DLLLOCAL RuntimeParseOptionsOverrideHelper(const RuntimeParseOptionsOverrideHelper&) = delete;
    DLLLOCAL RuntimeParseOptionsOverrideHelper& operator=(const RuntimeParseOptionsOverrideHelper&) = delete;

    //! sets the override of a call for a helper created without one; may be called once
    DLLLOCAL void set(const QoreCallParseOptionsOverride& o);

    //! sets the override of a call for a helper created without one on \a td, the current thread; may be called once
    /** @param td the current thread's data
        @param o the override
        @param new_gen true to give the caller restrictions a new generation always (see ThreadData::GrantSnapshot):
        for work that runs for other code (a thread, a callback); a call of module code that passes on equal
        restrictions keeps their generation otherwise
    */
    DLLLOCAL void set(ThreadData* td, const QoreCallParseOptionsOverride& o, bool new_gen = false);

    //! sets the override of a reflection call into another Program for a helper created without one; may be called
    //! once
    /** Sets \a mask and \a value, the restrictions of the reflection caller, as the override, and keeps the state of a
        sandboxed caller that the thread has: the sandboxed flag, the caller's application, the restrictions of the
        caller (and their generation) and the Program of foreign code; the code that the call runs is not the code of
        the module whose call set that state, so the module call state (the module Program, the Program of the override
        and the replacement of the module's own options) is cleared, and with it the relief of the module's declared
        domains (qore#8670)

        The restrictions of the caller are then kept without a module Program: they count as restrictions of the
        calling code (qore_get_calling_code_restrictions()), and the checks of the module's own code, which need the
        module Program, do not apply them.

        The caller's recorded application (including 0 on a module-started thread) is kept for the code that the call
        runs directly (QoreRuntimePoState::reflection_app), unless \a caller_pgm is a trusted host Program under
        explicit system-policy elevation (qore#7148) or a SandboxManager::callGoverned*() call, as it is with the
        module Program of a call with a call method of the Program object (qore#8682)
    */
    DLLLOCAL void setReflectionCall(const QoreParseOptions& mask, const QoreParseOptions& value,
            const QoreProgram* caller_pgm = nullptr);

    //! clears the override of the caller for a call, as set() with an empty override does; may be called once
    DLLLOCAL void setCleared();

    //! clears the override of the caller on \a td, the current thread; may be called once
    DLLLOCAL void setCleared(ThreadData* td);

    //! clears the override of the caller on \a td only if the thread's override state is not already cleared
    DLLLOCAL void setClearedIfNeeded(ThreadData* td);

    //! returns true if the override has been set
    DLLLOCAL bool isSet() const {
        return state;
    }

    //! restores the override that was in effect when the override was set, if it was set, and leaves the helper
    //! without one, so that it can be set again
    DLLLOCAL void reset() {
        if (state) {
            restore();
            state = nullptr;
        }
    }

private:
    //! the state of the thread (ThreadData::runtime_po_state) if the override has been set, or nullptr
    /** The state saved below is valid only if this is set (it is written by set() and read by restore() only), so it
        takes no initialization beyond that of its parse options: the helper is created on every call of a user
        variant, and is in the frame of each level of a recursion of user code (CodeEvaluationHelper), so the pointer
        is also the flag that tells whether the override has been set (tools/stack-usage-budgets.txt)
    */
    QoreRuntimePoState* state = nullptr;
    //! the state that set() replaced
    QoreRuntimePoState old;

    //! restores the state that set() replaced; inline, as it runs on every call of a user variant (qore#6446)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void restore() {
        assert(state);
        *state = old;
    }
};

//! The run-time parse options in effect on a thread: its options and the override that they were computed with
/** Taken in the thread that starts a new thread for code (the \c background operator, q_start_thread()), so that the
    new thread runs with the options of the code that started it, including the restrictions that apply to that code
    (qore#6208)
*/
struct QoreThreadRuntimeParseOptions {
    //! the run-time parse options, with the override applied
    QoreParseOptions po;
    //! the override that \a po was computed with (its \c td is always nullptr)
    /** The Programs that it names (\c module_pgm, \c override_pgm) are compared by identity only; each copy holds a
        dependency reference to them (QoreProgram::depRef()), so that their memory is not reused for another Program
        while the options can be installed, which would make an unrelated Program match them
    */
    QoreCallParseOptionsOverride override;
    //! the functional-domain restrictions of the calling code (see ThreadData::thread_caller_restrictions)
    QoreParseOptions caller_domain_restrictions;
    //! the restrictions of the calling code as qore_caller_lent_to_restricts_domain() sees them (a lent object's
    //! method lends nothing to them); set for the steps of an operation of the async I/O controller (qore#6844)
    QoreParseOptions lent_to_domain_restrictions;
    //! the restrictions that a Program that the calling code would create takes, recorded with
    //! @ref caller_domain_restrictions (see ThreadData::thread_program_creation; qore#7039)
    QoreProgramCreationRecord program_creation;
    //! the generation of the work of the capturing code, which the work that runs with the options continues
    //! (runtime_get_thread_generation()); 0 for options made otherwise, which leave the generation in effect (qore#7010)
    uint64_t work_gen = 0;
    //! true if the work that runs with the options is work of its own, which runs with a new generation: a thread
    //! that the capturing code starts, a handler that runs for every thread that enters a Program (qore#7010)
    bool new_work = false;
    //! true if the capturing code ran in a host Program called for a borrower restricted from external information
    //! (QoreLentProgramInfoHelper): the work runs as part of that call, and answers as the borrower would (qore#7693)
    bool lent = false;
    //! with \a lent, the host Program called; compared by identity only, with a dependency reference as above
    const QoreProgram* lent_target = nullptr;
    //! with \a lent, the Program of the borrower, or nullptr if none was identified (see QoreLentProgramInfoHelper)
    const QoreProgram* lent_borrower = nullptr;
    //! with \a lent, true if the record is a debugger-only record (see QoreLentProgramRecord::debugger_only;
    //! qore#8782)
    bool lent_debugger_only = false;
    //! with \a lent, true if the record is one of a sandboxed borrower or carried from a chain with one (see
    //! QoreLentProgramRecord::sandboxed_borrower; qore#9624)
    bool lent_sandboxed_borrower = false;
    //! true if the capturing code acts for a borrower that does not hold the DEBUGGER domain, also without \a lent
    //! (see QoreSandboxContext::lent_lacks_debugger; qore#8782): set on the record of the call, if any, and on the
    //! thread while the options are installed (ThreadData::thread_lent_lacks_debugger)
    bool lent_lacks_debugger = false;
    //! true if \a lent_lacks_debugger was decided for work that runs as part of the capturing code's call (the
    //! options of captureWithLentCall(), captureForThreadWithLentCall() or of an asynchronous step of an operation):
    //! it then replaces ThreadData::thread_lent_lacks_debugger while the options are installed, as the restrictions
    //! do, so that the work of a long-lived worker thread does not keep the decision for an earlier borrower;
    //! otherwise (options captured for callbacks of later events, which carry no lent call) it is added to it, so
    //! that such options never clear the decision of the work that installs them (qore#8782)
    bool lent_decided = false;
    //! the application Program that started a background thread, recorded only by captureForThread() (never by
    //! capture()) and read only by QoreCallContextScope::apply() so that a sandboxed module worker thread started
    //! with background can apply a CallContext of that same application and no other (qore#9827); compared by
    //! pointer+ID with a dependency reference so deleted or reused IDs never match
    const QoreProgram* started_by_app_pgm = nullptr;
    //! the Program ID paired with \a started_by_app_pgm, or 0 if none (qore#9827)
    qore_program_id_t started_by_app_pgm_id = 0;

    DLLLOCAL QoreThreadRuntimeParseOptions() = default;

    DLLLOCAL QoreThreadRuntimeParseOptions(const QoreThreadRuntimeParseOptions& old) : po(old.po),
            override(old.override), caller_domain_restrictions(old.caller_domain_restrictions),
            lent_to_domain_restrictions(old.lent_to_domain_restrictions), program_creation(old.program_creation),
            work_gen(old.work_gen), new_work(old.new_work), lent(old.lent), lent_target(old.lent_target),
            lent_borrower(old.lent_borrower), lent_debugger_only(old.lent_debugger_only),
            lent_sandboxed_borrower(old.lent_sandboxed_borrower), lent_lacks_debugger(old.lent_lacks_debugger),
            lent_decided(old.lent_decided), started_by_app_pgm(old.started_by_app_pgm),
            started_by_app_pgm_id(old.started_by_app_pgm_id) {
        refPrograms();
    }

    DLLLOCAL QoreThreadRuntimeParseOptions& operator=(const QoreThreadRuntimeParseOptions& other) {
        if (this != &other) {
            // the other's references are taken before this object's are released, as they can be the same Programs
            QoreThreadRuntimeParseOptions copy(other);
            std::swap(po, copy.po);
            std::swap(override, copy.override);
            std::swap(caller_domain_restrictions, copy.caller_domain_restrictions);
            std::swap(lent_to_domain_restrictions, copy.lent_to_domain_restrictions);
            std::swap(program_creation, copy.program_creation);
            std::swap(work_gen, copy.work_gen);
            std::swap(new_work, copy.new_work);
            std::swap(lent, copy.lent);
            std::swap(lent_target, copy.lent_target);
            std::swap(lent_borrower, copy.lent_borrower);
            std::swap(lent_debugger_only, copy.lent_debugger_only);
            std::swap(lent_sandboxed_borrower, copy.lent_sandboxed_borrower);
            std::swap(lent_lacks_debugger, copy.lent_lacks_debugger);
            std::swap(lent_decided, copy.lent_decided);
            std::swap(started_by_app_pgm, copy.started_by_app_pgm);
            std::swap(started_by_app_pgm_id, copy.started_by_app_pgm_id);
        }
        return *this;
    }

    DLLLOCAL ~QoreThreadRuntimeParseOptions() {
        derefPrograms();
    }

    //! returns the run-time parse options in effect on the current thread
    DLLLOCAL static QoreThreadRuntimeParseOptions capture();

    //! returns true if the options in effect on the current thread restrict nothing
    /** That is, no override is in effect, and no option that grants or denies access is set (no functional domain
        restriction, \c QDOM_ALL, and no positive option).  Code that runs with no options installed (a thread started
        without inheriting options, such as a callback worker of the AsyncIoController) is granted and denied the same
        access: the code that it runs sets the options of its own statements, and builtin code that it calls directly
        through a call reference sees no restriction either, so options captured from such code need not be kept;
        options without effect on access (the style options of \c %modern, for example) are then not applied to builtin
        code called directly, as before the options were captured.  Checked without copying the options or taking
        references to Programs.
    */
    DLLLOCAL static bool currentRestrictsNothing();

    //! returns the run-time parse options in effect on the current thread for a thread that it starts
    /** The thread inherits the restrictions of the code that starts it, but not the application that a call of
        module code runs for (\c app_pgm_id), which is attribution, not a restriction: what the thread adds later
        (timers, for example) belongs to the call that adds it, not to the caller of the code that started the
        thread, which a long-lived worker thread of a module does not serve only (qore#6208).  Nor the generation of
        the work of the starting code: what the thread runs is work of its own (qore#7010)
    */
    DLLLOCAL static QoreThreadRuntimeParseOptions captureForThread();

    //! sets the record of a lent Program call that the work runs as part of, with references to its Programs; \a target
    //! nullptr for a record that could not be pushed (qore#7693); \a debugger_only for a debugger-only record
    //! (qore#8782); \a sandboxed_borrower for a record of a sandboxed borrower or of a chain with one (qore#9624)
    DLLLOCAL void setLentCall(const QoreProgram* target, const QoreProgram* borrower, bool debugger_only,
            bool sandboxed_borrower);

    //! returns capture() with the record of the lent Program call that the capturing code runs in, if any: for work
    //! that runs as part of that call (a task that it submits, a step of an operation that it starts), not for
    //! callbacks that it registers for later events (qore#7693)
    DLLLOCAL static QoreThreadRuntimeParseOptions captureWithLentCall();

    //! returns captureWithLentCall(), with whether the capturing code acts for a borrower that does not hold the
    //! DEBUGGER domain taken from \a sandbox_ctx, which the same code captured just before with its budgets
    //! (QoreSandboxContext::lent_lacks_debugger), so that it is decided once for the work (qore#8782)
    DLLLOCAL static QoreThreadRuntimeParseOptions captureWithLentCall(const QoreSandboxContext& sandbox_ctx);

    //! returns captureForThread() with the record of the lent Program call that the capturing code runs in, if any:
    //! a thread that the code starts runs as part of that call (qore#7693)
    DLLLOCAL static QoreThreadRuntimeParseOptions captureForThreadWithLentCall();

private:
    //! sets the record of the lent Program call that the current code runs in, if any, with references to its
    //! Programs; \a lacks_debugger, if given, is whether the code acts for a borrower that does not hold the DEBUGGER
    //! domain, decided already by the caller (see qore_lent_capture_lacks_debugger())
    DLLLOCAL void addLentCall(const bool* lacks_debugger = nullptr);

    DLLLOCAL void refPrograms();
    DLLLOCAL void derefPrograms();
};

//! Records on the calling thread that code compiled in \a code_pgm runs in another Program, until
//! qore_thread_pop_foreign_code_entry() (qore#7202)
/** Called by the holds of such Programs (ProgramThreadCountContextHelper::holdForeignCodeProgram(),
    QoreForeignCodeProgramHold), so that the code counts as on the thread's stack while it runs, also while it runs
    code that it called (see qore_thread_sandboxed_entered_since())

    @return 0 for OK, -1 if no memory could be allocated, with the exception raised in \a xsink if it is given: the
    code must not run
*/
DLLLOCAL int qore_thread_push_foreign_code_entry(const QoreProgram* code_pgm, ExceptionSink* xsink);

//! Removes the innermost entry of qore_thread_push_foreign_code_entry() of \a code_pgm on the calling thread
DLLLOCAL void qore_thread_pop_foreign_code_entry(const QoreProgram* code_pgm);

//! Holds the Program that compiled code that runs in another Program while that code runs (qore#7202)
/** The code does not enter the Program that compiled it, while it refers to what is deleted with it (functions,
    classes, constants, types): the hold counts the thread in that Program as an entry into it does, so the deletion of
    the Program waits for the code, and a deletion by the code itself is deferred until the hold is released
    (qore_program_private::deferDerefIfRunning()).  For the paths that run such code other than the call helper
    (ProgramThreadCountContextHelper::holdForeignCodeProgram()): the direct closure calls of native code and the threads
    that such code starts
*/
class QoreForeignCodeProgramHold {
public:
    DLLLOCAL QoreForeignCodeProgramHold() = default;

    DLLLOCAL ~QoreForeignCodeProgramHold() {
        if (pgm) {
            release();
        }
    }

    QoreForeignCodeProgramHold(const QoreForeignCodeProgramHold&) = delete;
    QoreForeignCodeProgramHold& operator=(const QoreForeignCodeProgramHold&) = delete;

    //! takes the hold of \a code_pgm, which its caller keeps allocated (a variant of its code or a dependency
    //! reference)
    /** @param code_pgm the Program to hold
        @param xsink for PROGRAM-ERROR, and for the exceptions of the destructors that the completion of a deletion
        that the code made while it held the Program runs when the hold is released; it must outlive the hold.  Without
        one, those exceptions are reported with ExceptionSink::handleExceptions(): the installation of the options of a
        thread or callback (QoreThreadRuntimeParseOptionsHelper), which has no caller that receives exceptions when it
        ends

        @param on_stack true if the hold records that the code runs on the thread's stack
        (qore_thread_push_foreign_code_entry()); false for a caller that enters \a code_pgm right after the hold (a
        direct call of a closure, see UserClosureFunction::evalForeignClosure()), whose Program context records it

        @return 0 for OK, -1 if the Program cannot be entered (its deletion has started, or code is parsed in it), with
        PROGRAM-ERROR raised if \a xsink is given
    */
    DLLLOCAL QORE_INTERN_NOINLINE int hold(QoreProgram* code_pgm, ExceptionSink* xsink, bool on_stack = true);

    //! releases the hold, if any
    DLLLOCAL void reset() {
        if (pgm) {
            release();
        }
    }

private:
    QoreProgram* pgm = nullptr;
    //! receives the exceptions of the release, or nullptr (see hold())
    ExceptionSink* xsink = nullptr;
    int tid = 0;
    //! true if the hold recorded the code on the thread's stack (see hold())
    bool entry = false;

    DLLLOCAL QORE_INTERN_NOINLINE void release();
};

//! Installs the run-time parse options taken from the thread that started the current thread for its life
/** The thread starts with none: without them, the code that it runs would not run with the options of the code that
    started it, nor with the restrictions that apply to that code (qore#6208).  The options in effect before are
    restored when the helper is destroyed or reset.
*/
class QoreThreadRuntimeParseOptionsHelper {
public:
    //! installs \a o on the current thread; nothing if \a o is nullptr
    DLLLOCAL QoreThreadRuntimeParseOptionsHelper(const QoreThreadRuntimeParseOptions* o);

    //! restores the options in effect before, if they have not been restored yet
    DLLLOCAL ~QoreThreadRuntimeParseOptionsHelper() {
        reset();
    }

    //! restores the options in effect before the helper was created; called before the thread's data is deleted
    DLLLOCAL void reset() {
        if (override_helper) {
            override_helper.reset();
            restoreCallerRestrictions();
        }
        foreign_hold.reset();
    }

    //! releases the Program that compiled the code that the options were captured for, if it is held; the options stay
    //! in effect
    /** For the end of a thread, before its data is released: this completes a deletion of that Program that the thread
        made while it held it, whose destructors run Qore code and can leave data and thread resources in the thread
        (qore#9699)
    */
    DLLLOCAL void releaseProgram() {
        foreign_hold.reset();
    }

    //! returns true if the options name code compiled in another Program than the one it runs in (see
    //! QoreRuntimePoState::code_pgm) whose Program could not be held (its deletion has started): the code that the
    //! options were captured for must not run (qore#7202)
    DLLLOCAL bool foreignCodeRefused() const {
        return foreign_refused;
    }

    DLLLOCAL QoreThreadRuntimeParseOptionsHelper(const QoreThreadRuntimeParseOptionsHelper&) = delete;
    DLLLOCAL QoreThreadRuntimeParseOptionsHelper& operator=(const QoreThreadRuntimeParseOptionsHelper&) = delete;

private:
    //! sets the override and the options, and restores those in effect before (RuntimeParseOptionsOverrideHelper
    //! restores the run-time parse options too)
    std::optional<RuntimeParseOptionsOverrideHelper> override_helper;
    //! holds the Program that compiled the code that the options were captured for, while they are installed, if it
    //! is not the Program that the code runs in: the code that a thread or callback runs with them directly (the
    //! expression of the background operator) is not a call that holds it (qore#7202)
    QoreForeignCodeProgramHold foreign_hold;
    //! true if the Program of foreign_hold could not be held
    bool foreign_refused = false;
    //! the restrictions of the code that started the thread in effect before (ThreadData::thread_caller_restrictions)
    QoreParseOptions old_caller_restrictions;
    //! their generation (ThreadData::thread_caller_restrictions_gen)
    uint64_t old_caller_restrictions_gen = 0;
    //! the lent-to restrictions in effect before (ThreadData::thread_lent_to_restrictions)
    QoreParseOptions old_lent_to_restrictions;
    //! the restrictions for the creation of Programs in effect before (ThreadData::thread_program_creation)
    QoreProgramCreationRecord old_program_creation;
    //! true if the helper pushed the record of a lent Program call on the thread (qore#7693)
    bool lent_pushed = false;
    //! the host Program of the record pushed
    const QoreProgram* lent_target = nullptr;
    //! true if the helper could not push it, and counted it as a failed record instead (fails closed)
    bool lent_failed = false;
    //! the value of ThreadData::thread_lent_lacks_debugger before (qore#8782)
    bool old_lacks_debugger = false;
    //! the generation of the work in effect before (see runtime_get_thread_generation())
    uint64_t old_work_gen = 0;
    //! the application Program that started the thread in effect before (qore#9827)
    const QoreProgram* old_started_by_app_pgm = nullptr;
    qore_program_id_t old_started_by_app_pgm_id = 0;

    //! restores old_caller_restrictions, old_work_gen and old_started_by_app_pgm
    DLLLOCAL void restoreCallerRestrictions();
};

//! Returns the application Program and ID recorded by captureForThread() for the current thread (qore#9827)
/** Read only by QoreCallContextScope::apply(); gives no right by itself. */
DLLLOCAL void qore_get_thread_started_by_app(const QoreProgram*& pgm, qore_program_id_t& id);

DLLLOCAL RootQoreNamespace* getRootNS();
DLLLOCAL void updateCVarStack(CVNode* ncvs);
DLLLOCAL CVNode* getCVarStack();
DLLLOCAL void updateVStack(VNode* nvs);
DLLLOCAL VNode* getVStack();

//DLLLOCAL void setParseClass(QoreClass* c);
//! Returns the class context of the parse-time checks made in the current thread
/** That is the class of the code being parsed, or, while a QoreIRClassContextHelper is set, its class; the class
    context decides, for example, whether a class's private parent classes are accessible
    (qore_class_private::parseCheckPrivateClassAccess())
*/
DLLLOCAL QoreClass* parse_get_class();
//! Returns the class context of the parse-time checks made in the current thread; see parse_get_class()
DLLLOCAL qore_class_private* parse_get_class_priv();

//! Sets the class context of the parse-time checks made in the current thread while IR is lowered, analyzed or compiled
/** Code is lowered to IR, analyzed and compiled after it is parsed, in the class context of the code (the class of a
    method, or the class in which a closure was parsed: see qore_ir_function_class_context()), which is not the class
    being parsed in the thread, if any: a background compilation thread has no parse state at all, and a thread that
    lowers or compiles a function at runtime has none of that function's (qore#5750).  The parse-time type checks
    made meanwhile (QoreTypeInfo::parseAccepts(), for example) use this class context; helpers nest, and each restores
    the class context set before it.

    While a helper is set, parse_get_class_priv() returns its class whatever the thread's parse state is: code run
    meanwhile must not set the thread's class context (thread_set_class_and_ns(), QoreParseClassHelper) and expect to
    read it back; lowering, analysis and compilation parse nothing.
*/
class QoreIRClassContextHelper {
public:
    //! sets the class context; nullptr is the context of code outside a class
    DLLLOCAL QoreIRClassContextHelper(const qore_class_private* cls);

    //! sets the class context of an IR function: the class context of its code, or, for a function without code of
    //! its own (see qore_ir_function_class_context()), the context set for the function that it is part of, if any
    DLLLOCAL QoreIRClassContextHelper(const QoreIRFunction& func);

    //! returns true if a helper sets the class context of the current thread
    DLLLOCAL static bool isSet();

    //! restores the class context set before
    DLLLOCAL ~QoreIRClassContextHelper();

    QoreIRClassContextHelper(const QoreIRClassContextHelper&) = delete;
    QoreIRClassContextHelper& operator=(const QoreIRClassContextHelper&) = delete;

private:
    const qore_class_private* old_cls;
    bool old_set;
};
DLLLOCAL void thread_set_class_and_ns(const qore_class_private* new_cls, qore_ns_private* new_ns, const qore_class_private*& old_cls, qore_ns_private*& old_ns);
DLLLOCAL void thread_set_class_and_ns(const qore_class_private* new_cls, qore_ns_private* new_ns);
DLLLOCAL void thread_set_ns(qore_ns_private* new_ns, qore_ns_private*& old_ns);
DLLLOCAL void thread_set_ns(qore_ns_private* new_ns);
DLLLOCAL qore_ns_private* parse_get_ns();

DLLLOCAL void substituteObjectIfEqual(QoreObject* o);
DLLLOCAL QoreObject* substituteObject(QoreObject* o);

DLLLOCAL QoreException* catch_swap_exception(QoreException* e);
//! Sets the exception that a handler handled before an inner handler ran again, when the inner one ends (qore#8755)
DLLLOCAL void catch_restore_exception(QoreException* e);
DLLLOCAL QoreException* catch_get_exception();
//! Sets the sink that holds the exception that an on_error handler handles (its first exception) while the handler
//! runs, or nullptr; returns the sink that was set (qore#8755)
DLLLOCAL ExceptionSink* catch_swap_exception_sink(ExceptionSink* xsink);
//! Returns the exception being handled on the current thread (by the innermost catch block or on_error handler), or
//! nullptr; \a owner is the sink that holds it if an on_error handler handles it, nullptr if it is held by no sink
//! (qore#8755)
DLLLOCAL QoreException* catch_get_current_exception(ExceptionSink*& owner);

//! Returns true if the sink holds a thread_exit, which a try statement does not catch
/** An exception pending with the thread_exit is caught and deleted, as TryStatement::execImpl() does: it catches
    the exception, but the catch block does not run, since a statement block is not executed while the thread is
    exiting.  The IR interpreter and compiled code branch past the catch block when this returns true.
*/
DLLLOCAL bool qore_catch_thread_exit(ExceptionSink* xsink);

DLLLOCAL VLock* getVLock();
//! Releases the values that a signal handler left in the signal thread: its thread_local values, its data in the
//! Programs, with the thread-local data, and its thread resources; reports the exceptions that this raises
DLLLOCAL void end_signal_thread();
//! returns true if the current thread uses the cache of its local data of Programs with module lifetime (qore#7025)
DLLLOCAL bool q_thread_module_program_cache_enabled();
DLLLOCAL void delete_thread_local_data();

//! Ends cancellation for a thread that has stopped running the code a cancellation request targeted
/** Call this as soon as the targeted code has returned - at the start of thread teardown, or when a
    pooled worker finishes a task - so that the cleanup that follows (destructors, thread-resource
    callbacks, thread-local data deletion) cannot be aborted at one of its own cancellation check
    points, and so that a request aimed at one task cannot cancel unrelated later tasks scheduled on
    the same worker thread.

    Cleanup that runs while the targeted code is still on the stack must use
    @ref qore_push_cancel_deferral() instead, so that the request survives the cleanup.

    @param terminating true if the thread itself is finishing, in which case cancellation is also
    deferred for the rest of the thread's life, so that a request delivered while teardown is
    already running cannot abort it either.  That deferral needs no matching pop: it lives in the
    thread data, which is deleted as the thread finishes.  Pass false for a pooled worker that will
    go on to run further tasks and must stay cancellable.
*/
DLLLOCAL void end_thread_cancellation(bool terminating = false);

//! Returns the number of destructors that the current thread started (QoreDestructorCancelHelper), 0 for a thread
//! without thread data, which runs no destructor code (qore#8792)
/** A destructor is counted when the destructor or the system destructor of a class of an object starts, before it
    runs any code; deleting an object runs no other code, so an unchanged count after a deletion means that it ran
    no code.
*/
DLLLOCAL uint64_t qore_thread_destructor_runs();

struct qore_es_private;

//! True while a release of exceptions on the current thread has reached its hard cap (see
//! QoreExceptionReleaseScope): the few builtin destructors that run a Qore method check this and skip that call, so
//! the release can end (qore_es_private::releaseExceptions())
DLLLOCAL bool qore_exception_release_at_hard_cap() noexcept;

//! Leaves out the destructors of Qore code that the current thread would run while the object exists
/** Used for the release of exceptions whose destructors raise exceptions without an end, see
    qore_es_private::releaseExceptions().  The members and the private data of an object whose destructor is left out
    are released, as for a destructor that QoreDestructorCancelHelper::skip() leaves out; the destructors of builtin
    classes are run.
*/
class QoreDestructorSkipHelper {
public:
    DLLLOCAL QoreDestructorSkipHelper();
    DLLLOCAL ~QoreDestructorSkipHelper();

    //! records a destructor that was left out
    DLLLOCAL void add(const char* user_class) noexcept;

    //! returns the number of destructors that were left out
    DLLLOCAL size_t count() const {
        return skipped;
    }

    //! raises the exception that names the classes of the destructors that were left out
    /** @param exceptions the number of exceptions raised before the destructors were left out
        @param xsink raises the exception
    */
    DLLLOCAL void raise(unsigned exceptions, ExceptionSink* xsink) const;

    DLLLOCAL QoreDestructorSkipHelper(const QoreDestructorSkipHelper&) = delete;
    DLLLOCAL QoreDestructorSkipHelper& operator=(const QoreDestructorSkipHelper&) = delete;

private:
    //! the most class names that are recorded
    static constexpr size_t MaxNames = 5;
    //! the thread's data, or nullptr if the thread has none (it runs no destructor of Qore code then)
    ThreadData* td;
    //! the helper in effect before, if any
    QoreDestructorSkipHelper* prev = nullptr;
    size_t skipped = 0;
    std::vector<std::string> names;
    bool more_names = false;
};

//! Tracks the release of a chain of exceptions on the current thread (qore_es_private::releaseExceptions())
/** The release state is kept on the thread, not on the call, so a destructor whose own release raises again (it
    clears another sink, re-entering the release) shares one budget with the release it ran under; otherwise each
    nested release would start its own and the recursion would be unbounded.  The soft limit
    (QORE_EXCEPTION_RELEASE_MAX) leaves out the destructors of Qore classes that are not part of a library
    module; the hard cap
    (QORE_EXCEPTION_RELEASE_HARD_MAX) leaves out every Qore destructor and lets only builtin destructors run, so a
    release that keeps raising ends at the cap; a chain of nested releases whose count returns (object deletions
    deferred past the deletion-recursion depth) is bounded instead by the stack-depth check.  The limit counts
    exceptions, not rounds: the number seen at once is
    the finished-and-reported count plus the chain the working sink still holds plus the starting chains of the
    nested releases that are still running.  Only the thread that creates the helper reads or writes the state it
    changes.
*/
class QoreExceptionReleaseScope {
public:
    //! @param starting_chain the number of exceptions in the chain this release begins with; a nested release (one
    //! entered while another is still running on the thread) counts its starting chain against the limit while it
    //! runs, the outermost release does not
    //! @param working_sink the release's working sink, whose live exception count is part of the number seen at once
    DLLLOCAL QoreExceptionReleaseScope(unsigned starting_chain, qore_es_private* working_sink);
    DLLLOCAL ~QoreExceptionReleaseScope();

    //! true for the outermost release on the thread: the one that holds the skip recorder and reports the summary
    DLLLOCAL bool outermost() const noexcept;

    //! records one finished turn of the release: \a n exceptions were reported and detached from the working sink
    DLLLOCAL void addFinished(unsigned n) noexcept;

    //! true once the release has reached its hard cap (QORE_EXCEPTION_RELEASE_HARD_MAX)
    DLLLOCAL bool hitHardCap() const noexcept;

    //! the greatest number of exceptions the release held at once since the outermost release started
    DLLLOCAL unsigned peak() const noexcept;

    DLLLOCAL QoreExceptionReleaseScope(const QoreExceptionReleaseScope&) = delete;
    DLLLOCAL QoreExceptionReleaseScope& operator=(const QoreExceptionReleaseScope&) = delete;

private:
    //! the thread's data, or nullptr if it has none
    ThreadData* td;
    //! the thread's working-sink pointer saved on entry and restored on return, so a nested release gives the outer
    //! one back when it ends
    qore_es_private* prev_sink = nullptr;
    //! the starting-chain count this release added to the thread's nested total (0 for the outermost), removed on
    //! return
    unsigned added_nested = 0;
};

//! Applies the cancellation rule for destructors to the destructor of one class in an object's class hierarchy
/** Used around the code of each class's own destructor (not its base classes', which have their own helper); see
    "Destructors" in design/cooperative-cancellation.md:

    - a trusted class (defined by a Program without a sandbox manager, or a builtin class): cancellation and program
      interrupts are deferred while its destructor runs, so the destructor completes on a cancelled or interrupted
      thread; the pending request is left untouched and is raised at the first cancellation point after the
      destructor returns.  A sandbox limit (an expired call budget, a memory limit) is deferred only for the time and
      the memory that all cleanups of the call share (qore_thread_in_cleanup()), and code of a
      Program with a sandbox manager that the destructor calls does not get the deferral
      (ProgramThreadCountContextHelper suspends it)
    - a sandboxed class (defined by a Program with a sandbox manager): its destructor never runs under any
      cancellation deferral; if a request is pending that a cancellation point would deliver (a thread cancellation
      in scope, a program interrupt or a sandbox limit), skip() is true and the destructor is not run: the object's
      members and private data are released as when it is obliterated

    Only the thread that creates the helper reads or writes the state it changes.  Each helper counts a destructor
    started by the thread (qore_thread_destructor_runs(), qore#8792).
*/
class QoreDestructorCancelHelper {
public:
    //! Applies the rule for a class whose code is (\a sandboxed true) or is not governed by a sandbox manager
    /** @param sandboxed true if the code of the class is restricted (see
        qore_class_private::isRestrictedDestructorCode())
        @param cls the class whose Qore destructor runs, or nullptr for the native destructor of a builtin class: the
        destructor of a class of a Program that a sandbox governs is skipped, without an exception, in the deletion of a
        Program of that sandbox whose budget is used up (qore#9751; see qore_class_private::deletionTimeOver())
    */
    DLLLOCAL QoreDestructorCancelHelper(bool sandboxed, const qore_class_private* cls = nullptr,
            ExceptionSink* xsink = nullptr);

    //! Restores the deferral state of the thread
    DLLLOCAL ~QoreDestructorCancelHelper();

    //! True if the destructor of the class must not run
    DLLLOCAL bool skip() const {
        return skip_dtor;
    }

    DLLLOCAL QoreDestructorCancelHelper(const QoreDestructorCancelHelper&) = delete;
    DLLLOCAL QoreDestructorCancelHelper& operator=(const QoreDestructorCancelHelper&) = delete;

private:
    //! the thread's data, or nullptr if the thread has none (then nothing is changed)
    ThreadData* td = nullptr;
    //! the deferral depths of the thread, saved while a sandboxed destructor runs
    unsigned saved_defer = 0;
    uint64_t saved_dtor_defer = 0;
    //! true if the destructor deferral of a trusted class was pushed
    bool pushed = false;
    //! true if the deferral of the thread was suspended for a sandboxed class
    bool suspended = false;
    //! true if the destructor must not run
    bool skip_dtor = false;
    //! true if the destructor was recorded as a cleanup in a call of a sandbox (see qore_cleanup_is_governed())
    bool marked = false;
};

//! Defers thread cancellations, cancellation scopes, and program interrupts on the current thread while
//! process-end teardown runs (QoreProgramHelper::~QoreProgramHelper() and qore_cleanup()), without clearing any
//! pending request and without deferring sandbox limits (qore#10197)
/** Uses the same limits-only deferral counter as QoreDestructorCancelHelper for trusted classes
    (ThreadData::dtor_cancel_defer_count) without counting a destructor run:
    - pending thread cancellations, cancellation scopes, and program interrupts do not abort exit hooks,
      module delete closures, global/static destructors, or main Program teardown;
    - sandbox call budgets and memory limits (QCR_SANDBOX_LIMIT) are still enforced, and entering restricted
      code or a sandboxed destructor still suspends the deferral;
    - OS signals (SIGINT/SIGTERM/SIGKILL) and exit() are unaffected and still terminate a hanging teardown;
    - child Program deletion does not use this helper and stays interruptible.
*/
class QoreProcessEndCancelDeferralHelper {
public:
    DLLLOCAL QoreProcessEndCancelDeferralHelper();
    DLLLOCAL ~QoreProcessEndCancelDeferralHelper();

    DLLLOCAL QoreProcessEndCancelDeferralHelper(const QoreProcessEndCancelDeferralHelper&) = delete;
    DLLLOCAL QoreProcessEndCancelDeferralHelper& operator=(const QoreProcessEndCancelDeferralHelper&) = delete;

private:
    ThreadData* td = nullptr;
};

//! The deadline of a wait with a timeout whose condition wait can end before the timeout without its predicate
/** A condition wait can end early: a spurious wakeup, a wakeup for a cancellation request that is not delivered (out
    of the thread's scope, or for another Program's interrupt), or another waiter that took what it waited for.  A
    caller that waits again must wait only for the rest of its timeout, so that the timeout is not restarted.
*/
class QoreWaitDeadline {
public:
    //! A deadline \a timeout_ms from now if \a timeout_ms is positive, otherwise none
    DLLLOCAL explicit QoreWaitDeadline(int64 timeout_ms) : deadline_us(timeout_ms > 0
            ? q_get_monotonic_us() + timeout_ms * 1000 : 0) {
    }

    //! True if there is a deadline
    DLLLOCAL bool active() const {
        return deadline_us;
    }

    //! The timeout in ms of the next wait: at least 1 before the deadline, 0 once it has passed; needs a deadline
    DLLLOCAL int64 remainingMs() const {
        assert(deadline_us);
        int64 remaining_us = deadline_us - q_get_monotonic_us();
        return remaining_us <= 0 ? 0 : (remaining_us + 999) / 1000;
    }

private:
    int64 deadline_us;
};

//! Returns true if the code of the Program is sandboxed
/** True if the Program has or had a sandbox manager, or was created by sandboxed code, by Qore code or by C++ code
    acting for it (see qore_caller_is_sandboxed()), or is a user module that a sandboxed Program loaded by a path it
    chose; false for a Program that trusted code created (the host, library code, a module loaded by trusted code).
    Never changes from true to false.
*/
DLLLOCAL bool qore_program_is_sandboxed(const QoreProgram* pgm);

//! Refuses a change of a Program that no sandbox governs through the debugging API (ProgramControl, Breakpoint,
//! DebugProgram) to code that a sandbox governs or that may not read external information (qore#6948)
/** The objects of the debugging API are not the Program object that a process-wide registration may have accepted,
    so the registered-object check of that object cannot run for them: the change is refused to such code whatever
    the Program's registration.  Fails closed.

    A sandboxed Program that a registration accepted as a handle is protected as well: such code, other than the
    Program's own, makes no change with \a attach there (qore_program_check_governed_debug(), qore#9790).

    @param p the Program changed; nullptr for none (nothing is checked)
    @param what the change, phrased for a Program (ex: \c "assign a breakpoint to")
    @param xsink raises \c SANDBOX-ACCESS-ERROR or \c SANDBOX-REGISTRATION-ERROR if the change is refused
    @param attach true for a change that attaches or changes a debugger, a breakpoint or a data breakpoint, or that
    moves a thread of the Program; false for one that only removes something, ends or interrupts threads, or that has
    a check of its own for a sandboxed Program

    @return 0 if the change is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_program_control_check_change(QoreProgram* p, const char* what, ExceptionSink* xsink,
        bool attach = false);

//! Returns a new context of the sandbox that governs the code of a Program, or nullptr if no manager governs it
/** The context records the sandbox that governs the Program's code whoever calls it (its own manager combined with
    the sandbox of the code that created it, see qore_program_private::getSandboxManagerRef()), as the provenance of
    an object that the code creates would record it, without the sandboxes of a caller; it captures no budgets.  For
    the publisher of a lazy value whose builder records no provenance but runs the code of a sandboxed Program
    (qore#8574).  The caller owns the reference returned.

    @throw std::bad_alloc the context or a composition of the managers could not be allocated
*/
DLLLOCAL QoreSandboxContext* qore_program_sandbox_context(const QoreProgram* pgm);

//! Returns the restriction epoch of the process (qore#7303)
/** A process-wide counter, never 0, that changes before and after every change of state that can make the code of a
    Program, a class or a call reference restricted (see QoreRestrictionChangeHelper): an answer that code is not
    restricted, made while the epoch did not change, stays valid while the epoch has the same value.  Read with
    acquire ordering, so that a reader that sees a value also sees the state changes made before it.
*/
DLLLOCAL int64 qore_restriction_epoch();
//! Returns the restriction epoch that the calling code gets: 0 for restricted code (qore#7303)
/** What SandboxManager::getRestrictionEpoch() returns, and qore_rt_restriction_epoch(), which JIT and AOT code calls
    in its place (qore#7856); defined in lib/QC_SandboxManager.qpp
*/
DLLLOCAL int64 qore_restriction_epoch_for_caller();

//! Changes the restriction epoch (qore#7303); see QoreRestrictionChangeHelper
DLLLOCAL void qore_restriction_epoch_bump();

#ifdef DEBUG
//! Pauses a change of state after its first change of the restriction epoch if a test asked for it (debug builds)
DLLLOCAL void qore_dbg_restriction_change_pause();
//! Makes the next change of state that can make code restricted in the given Qore thread pause after its first
//! change of the epoch
DLLLOCAL void qore_dbg_restriction_change_arm(int tid);
//! Waits until a change of state is paused; returns false if the timeout passed first
DLLLOCAL bool qore_dbg_restriction_change_wait_paused(int64 timeout_ms);
//! Lets a paused change of state go on
DLLLOCAL void qore_dbg_restriction_change_resume();
//! Counts a check made by a check that gives an epoch (debug builds)
DLLLOCAL void qore_dbg_restriction_check_inc();
//! Returns the number of checks made by the checks that give an epoch (debug builds)
DLLLOCAL int64 qore_dbg_restriction_check_count();
#endif

//! Marks a change of state that can make code restricted (qore#7303)
/** Changes the restriction epoch before the change is made, so that no answer that the code is trusted made before
    can be reused once the change can be seen, and again after it is made, so that no answer made while the change
    was being made (with the new epoch, from the state before the change) can be reused once it is made.  Create it
    in the scope of the change, before the first store.
*/
class QoreRestrictionChangeHelper {
public:
    DLLLOCAL QoreRestrictionChangeHelper() {
        qore_restriction_epoch_bump();
#ifdef DEBUG
        // a test can pause the change here, between the changes of the epoch (see qore_dbg_restriction_change_arm())
        qore_dbg_restriction_change_pause();
#endif
    }

    DLLLOCAL ~QoreRestrictionChangeHelper() {
        qore_restriction_epoch_bump();
    }

    QoreRestrictionChangeHelper(const QoreRestrictionChangeHelper&) = delete;
    QoreRestrictionChangeHelper& operator=(const QoreRestrictionChangeHelper&) = delete;
};

//! Releases the values of the per-Program cache of library classes of the Program (see
//! SandboxManager::setProgramCacheValue()); called when the Program is deleted, while its code can still run
DLLLOCAL void qore_program_cache_release_values(QoreProgram* pgm, ExceptionSink* xsink);

//! Marks the Program's code as sandboxed (see qore_program_is_sandboxed())
DLLLOCAL void qore_program_mark_sandboxed(QoreProgram& pgm);

//! Returns true if the Program is sandboxed or its parse options restrict a functional domain
DLLLOCAL bool qore_program_code_is_untrusted(const QoreProgram* pgm);

//! Returns the innermost Program on the call stack of the current thread whose code is not trusted, or nullptr
/** For limits that code must not escape by having other code act for it: what the code of a Program makes counts for
    the innermost Program with untrusted code (see qore_program_code_is_untrusted()) that is on the stack, also below
    trusted or module code that it called, and also if a parse or module load in another Program replaced it as the
    current Program.  Code compiled in another Program than the one it runs in is that Program's code.

    Unlike the lookup of the governing sandbox, it finds a Program that only its parse options restrict.

    The code that loads library code is not found while that code is initialized, as the state that it makes belongs to
    no caller, unless the loading code is not trusted itself: then the walk goes on to it, as the library code has its
    sandbox.  A lift ends the effect of the barriers below it.  The code that calls a trusted build is not found while
    the build runs.

    Only what is on the stack of this thread is found: not the code that started the thread or that submitted a
    continued operation, and not the code that created a callback, if their Program is not on the stack; their sandbox
    is found with qore_caller_sandbox_ref().

    Takes no lock and allocates nothing: it reads the data of the thread and atomic variables of the Programs, so it
    can be called while the thread parses or holds a lock.

    @param through_loads false if untrusted code that loads library code is not found either while that code is
    initialized: for what belongs to the library code itself, which is shared by the whole process, such as its Program

    @return the Program, not referenced: it is valid only while the caller runs on this stack
*/
DLLLOCAL const QoreProgram* qore_innermost_untrusted_program(bool through_loads = true);

//! Returns true if the Program is restricted (qore_program_is_restricted()) or its parse options restrict a
//! functional domain (qore#7737)
/** As qore_program_code_is_untrusted(), for the rules that restrict what code may do: a Program that a trusted
    (governed) sandbox governs is not
*/
DLLLOCAL bool qore_program_code_is_restricted_or_untrusted(const QoreProgram* pgm);

//! Returns true if the code that calls the current builtin is not trusted itself (issue #5659)
/** True if the current Program is sandboxed (see qore_program_is_sandboxed()) or restricts a functional domain.
    Unlike qore_caller_is_untrusted(), trusted code that a sandbox governs because sandboxed code called it (a
    callback of the host, for example) is trusted: it acts on its own behalf when it changes a sandbox manager or
    issues a module command, and passing such an API what a sandboxed caller supplied is that code's responsibility.
*/
DLLLOCAL bool qore_calling_code_is_untrusted();

//! Returns qore_calling_code_is_untrusted() for a caller that knows that the code of \a trusted is trusted
/** Skips the test of a Program of the calling code that is \a trusted (the common case of the host attestation's
    capture of a closure or call reference created by the code of its own Program, qore#8257).

    @param trusted a Program whose code the caller tested with qore_program_code_is_untrusted() and found trusted
*/
DLLLOCAL bool qore_calling_code_is_untrusted_besides(const QoreProgram* trusted);

//! Returns true if the code that calls the current builtin is the code of a sandboxed Program (qore#6749)
/** For a builtin that returns process-wide state that the host configures, such as the application registry: the
    code of a sandboxed Program (see qore_program_is_sandboxed()), also of a Program that sandboxed code created or of
    a user module that a sandboxed Program loaded by its path, does not get the state, while library module code that
    reads it to serve a sandboxed caller still does; such code is responsible for what it returns to its caller.
    Unlike qore_caller_is_sandboxed(), only the code that calls the builtin is looked at, not the code that it serves.
*/
DLLLOCAL bool qore_calling_code_is_sandboxed();

//! Returns true if the sandbox of the calling code allows uncontrolled APIs, not counting its restricted callers
/** As qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Policy), where the first Program with a manager
    of its own that governs alone ends the walk also if the manager allows uncontrolled APIs (a trusted manager): the
    code that a trusted manager governs is judged by that manager for the caller-judged APIs, also while it runs for
    restricted code, which makes it restricted for every other API of the domain (qore#8947; see
    check_sandbox_restricted_builtin())
*/
DLLLOCAL bool qore_calling_code_sandbox_allows_uncontrolled_apis();

//! Records that code that is not trusted (see qore_calling_code_is_untrusted()) in the current Program created \a sm
/** Called by the SandboxManager constructors that %Qore code calls; see qore_sandbox_manager_check_change()
*/
DLLLOCAL void qore_sandbox_manager_record_creator(const QoreSandboxManager* sm);

//! The resource limits of the sandboxes that govern the calling code (qore#9420)
/** Each value is the tightest limit of the sandboxes that govern the code: those of its calls (the wall-time, CPU-time,
    stack and memory limits of the call budgets of the thread, see QoreSandboxBudgetStack) and that of the sandbox that
    its threads are counted against (see QoreInheritedSandbox::capture()); 0 if none of them has the limit.
*/
struct QoreSandboxLimitCaps : public QoreSandboxCallLimits {
    //! the most threads at once
    int64 max_threads = 0;
    //! the waiting tasks and timers of the async I/O controller
    /** Unlike the other limits, these are also set for trusted code that acts for code that is not trusted (see
        qore_caller_is_untrusted())
    */
    int64 async_tasks = 0;
    int64 async_timers = 0;
    //! the accounts of the sandboxes that govern the code: the creators of a sandbox that it creates
    QoreSandboxAccountList creators;
};

//! Returns the resource limits that the sandboxes that the calling code creates cannot exceed (qore#9420)
/** For code that is not trusted (see qore_calling_code_is_untrusted()), the limits of the sandboxes that govern it
    (QoreSandboxLimitCaps); all 0 for other code, which a sandbox that it creates or changes does not cap.  May throw
    std::bad_alloc
*/
DLLLOCAL QoreSandboxLimitCaps qore_sandbox_limit_caps();

//! Caps the limits of a SandboxManager that the calling code creates at those of the sandboxes that govern it
/** Called by the SandboxManager constructors that %Qore code calls (constructor, copy() and the presets), so that code
    that is not trusted cannot create a sandbox that reports looser limits than its own (qore#9420); each limit of \a sm
    that is unlimited or looser than its cap in \a caps is set to the cap.  The caller reads \a caps with
    qore_sandbox_limit_caps() before it creates \a sm, so that nothing is left to release if that throws; does not throw
    \a sm takes over the creators in \a caps, as what waits for it in the async I/O controller counts in them too
*/
DLLLOCAL void qore_sandbox_manager_cap_limits(QoreSandboxManager* sm, QoreSandboxLimitCaps& caps);

//! Checks a resource limit that the calling code sets on a sandbox against the limit of the sandboxes that govern it
/** Code that is not trusted cannot set a limit looser than its cap (qore_sandbox_limit_caps()): a value above the cap,
    or no limit (a value of 0 or less) where it has one (qore#9420)

    @param value the limit to set; 0 or less is no limit
    @param cap the cap, 0 for none
    @param unit the unit of the values, for the exception (ex: \c "bytes")
    @param what the API, for the exception
    @param xsink raises \c SANDBOX-ACCESS-ERROR if the limit is looser than the cap

    @return 0 if the limit may be set, -1 if an exception was raised
*/
DLLLOCAL int qore_sandbox_check_limit_cap(int64 value, int64 cap, const char* unit, const char* what,
        ExceptionSink* xsink);

//! Checks the CPU time limit for each period that the calling code sets against that of the sandboxes that govern it
/** As qore_sandbox_check_limit_cap(), for the two values of QoreSandboxManager::setCPUPeriodLimit(): a limit is not
    looser than the cap if it allows no more CPU time in periods that are not shorter (qore#10150)

    @param limit_ms the limit to set; 0 or less is no limit
    @param period_ms the length of the periods to set
    @param caps the caps (qore_sandbox_limit_caps())
    @param what the API, for the exception
    @param xsink raises \c SANDBOX-ACCESS-ERROR if the limit is looser than the cap

    @return 0 if the limit may be set, -1 if an exception was raised
*/
DLLLOCAL int qore_sandbox_check_cpu_period_cap(int64 limit_ms, int64 period_ms, const QoreSandboxLimitCaps& caps,
        const char* what, ExceptionSink* xsink);

//! Sets the budget of a sandbox for time zones loaded from paths (qore#7566)
/** Only code that is not restricted (see qore_caller_is_untrusted()) can raise either limit, also of a manager that
    restricted code created; restricted code can only lower them.

    @param sm the manager; a composite manager has no budget of its own (its members' budgets apply)
    @param max_zones the most zones (name entries); 0 = path zones are refused
    @param max_bytes the most memory in bytes; 0 = path zones are refused

    @return 0 for OK, -1 if an exception was raised
*/
DLLLOCAL int qore_sandbox_set_tz_path_limits(QoreSandboxManager* sm, int64 max_zones, int64 max_bytes,
        ExceptionSink* xsink);

//! the type of SandboxManager::getTimeZonePathLimits() (qore#7566)
DLLLOCAL extern const TypedHashDecl* hashdeclSandboxTimeZonePathInfo;
DLLLOCAL extern const TypedHashDecl* hashdeclSandboxAsyncQueueInfo;
DLLLOCAL extern const TypedHashDecl* hashdeclSandboxAccessRefusalInfo;

//! the type of SandboxManager::getCPUPeriodLimit() (qore#10150)
DLLLOCAL extern const TypedHashDecl* hashdeclSandboxCpuPeriodInfo;

//! the type of the elements of SandboxManager::getCallCPUTimes() (qore#10150)
DLLLOCAL extern const TypedHashDecl* hashdeclSandboxCallCpuInfo;

//! Checks that the code running on the current thread may change \a sm (issue #5659)
/** Trusted code may change any sandbox manager; code that is not trusted (see qore_calling_code_is_untrusted()) may
    change only one that code of its own Program created (see qore_sandbox_manager_record_creator()): not the one that governs
    it, which it can get with Program::getSandboxManager(), nor one that governs another Program, which could
    otherwise be loosened or have its interrupt cleared.

    @param sm the manager to change
    @param what the API, for the exception
    @param xsink raises \c SANDBOX-ACCESS-ERROR if the change is refused

    @return 0 if the change is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_sandbox_manager_check_change(const QoreSandboxManager* sm, const char* what, ExceptionSink* xsink);

//! Returns true if the code running on the current thread is sandboxed, or acts for sandboxed code
/** Decides whether a Program is sandboxed (issue #5659):
    - when it is created, in the QoreProgram constructors (qore_program_private), so that it holds wherever a
      Program is created: by Program::constructor() and ProgramControl::createEvalProgram(), by the module manager
      for a module, or by a module's C++ code;
    - when code is parsed in it (qore_program_private::markSandboxedParse()): a Program that sandboxed code adds
      code to is sandboxed from then on, as is every class that it already has, since the code that it runs is then
      partly the sandbox's; it is called before the parse switches to the Program.

    True if a sandboxed Program is on the thread's call stack (also one without a manager of its own, which
    sandboxed code created and trusted code calls), or if a sandbox governs the thread (trusted code that sandboxed
    code calls, see qore_find_thread_sandbox_manager_ref()).

    Under a module initialization barrier (see QoreModuleInitSandboxBarrierHelper), the code that loads library code
    is not looked at: a Program that library code's own initialization creates, or parses code in, is trusted, also
    when sandboxed code loads the library first, so that whether shared library state is trusted never depends on
    which code loaded the library first.  Library initialization that parses code that sandboxed code supplied
    (registered with the library before it is loaded, for example) is responsible for parsing it in a sandboxed
    Program.

    Fails closed: true if the governing sandbox cannot be resolved for lack of memory.
*/
DLLLOCAL bool qore_caller_is_sandboxed(qore_program_id_t* pgm_id = nullptr);
//! Returns true if the calling code may change a process-wide registry: the decision of
//! qore_check_process_wide_registration() without the exception (code that is sandboxed, acts for sandboxed code, or
//! may not read external information, PO_NO_EXTERNAL_INFO, may not; qore#6948); fails closed
DLLLOCAL bool qore_process_wide_registration_allowed();

class QoreFunction;

//! Returns qore_caller_is_restricted() for a builtin method of Serializable that serializes its receiver (qore#7146)
/** The innermost frame of provenance is not counted if the call of that method applied it for the receiver (see
    qore_mark_serializing_receiver_frame()): the method serializes the object for the code that called it, as
    Serializable::serialize() with the object as its argument does, which applies no provenance, so the code that
    called it decides.  Every other frame of provenance counts: one that a method or the destructor of the receiver
    applied, in which the call applied none as its context was the same, the method calls of other objects, call
    references and closures; as do the Programs of the stack, the code of sandboxed Programs that runs in other
    Programs and the sandboxes of continued operations and of the code that started the thread

    @param receiver the object whose method serializes it, or nullptr

    Restricted code as the restriction rules decide it (qore_caller_is_restricted(), qore#7737); fails closed as it
*/
DLLLOCAL bool qore_receiver_caller_is_restricted(const QoreObject* receiver);

//! Returns true if the calling code is restricted from a functional domain that the host lends with an object
//! (file system, network or external information; qore#7052), as qore_caller_lent_to_restricts_domain() sees it: a
//! method of a lent object lends nothing to it, so the code that the object was lent to counts (qore#7983)
/** Decides whether the non-public state of an object that trusted code lent is withheld from the code that serializes
    or formats it, as it is from sandboxed code (see QoreSerializationCaller::restricts()).  Costs a flag test in a
    process where no Program ever restricted a functional domain (qore_program_restrictions_seen)
*/
DLLLOCAL bool qore_caller_restricts_lent_domain();

//! Returns true if the given parse options restrict a functional domain that the host lends with an object (file
//! system, network or external information; qore#7052, qore#8007)
DLLLOCAL bool qore_parse_options_restrict_lent_domain(const QoreParseOptions& po);

//! As qore_receiver_caller_is_restricted(), for any sandboxed code (qore_caller_is_sandboxed()), as the owner rule of
//! the non-public members of objects (qore#7033) decides; fails closed
DLLLOCAL bool qore_receiver_caller_is_sandboxed(const QoreObject* receiver);

//! Marks the provenance frame that \a frame applied for the receiver of the call of a builtin method of Serializable
//! that serializes it (see qore_receiver_caller_is_restricted()); nothing if it applied none
DLLLOCAL void qore_mark_serializing_receiver_frame(const QoreSandboxProvenanceHelper& frame);

//! Clears the mark of the innermost provenance frame if it is the one that the call of a builtin method of
//! Serializable applied for \a receiver; returns true if it was cleared (qore#7146)
/** The exemption is decided once, at the start of the builtin call; the code that the call runs afterwards (the
    serialization hooks of the object's classes, the methods of an output stream that the call writes to) then sees
    the frame unmarked for the rest of the call, so that it counts for that code; the mark is not set again, as the
    frame is removed when the call returns
*/
DLLLOCAL bool qore_clear_serializing_receiver_frame(const QoreObject* receiver);

//! Applies the origin that an object records for the calls of its builtin methods (qore_object_private::builtin_origin)
//! as a provenance frame for the call of a builtin method, recorded as a builtin method's receiver frame (qore#7039)
/** The frame is allocated only for an object with a builtin origin, and the member of CodeEvaluationHelper and
    QoreDirectBuiltinCall that holds it is one byte (that it pushed one): a frame in CodeEvaluationHelper itself would
    be on the stack at every level of a recursion of interpreted code (tools/stack-usage-budgets.txt), also for every
    call of an object without a builtin origin, the usual case.  As a member, it removes the frame also when the
    constructor of its owner exits with a C++ exception (std::bad_alloc, qore#7466)
*/
class QoreBuiltinOriginFrame {
public:
    DLLLOCAL QoreBuiltinOriginFrame() = default;

    //! removes the frame that push() pushed, the innermost provenance frame of the thread then
    DLLLOCAL ~QoreBuiltinOriginFrame() {
        if (pushed) [[unlikely]] {
            pop();
        }
    }

    //! applies \a self's builtin origin as the innermost provenance frame, if it has one; called at most once
    /** @return 0 if a frame was pushed or none is needed, -1 if the frame could not be allocated (MEMORY-ALLOCATION-ERROR
        is raised in \a xsink: the builtin method must not run without its receiver's origin)
    */
    DLLLOCAL int push(const QoreObject* self, const QoreStackLocation* call_loc, ExceptionSink* xsink);

    QoreBuiltinOriginFrame(const QoreBuiltinOriginFrame&) = delete;
    QoreBuiltinOriginFrame& operator=(const QoreBuiltinOriginFrame&) = delete;

private:
    //! true if push() pushed a frame
    bool pushed = false;

    DLLLOCAL static void pop();
};

//! Marks the provenance frame that \a frame applied for the receiver of a call of a builtin method (qore#7039)
/** The form-only predicate qore_caller_no_host_dirs() does not count such a frame when it is the innermost one; the
    owner checks (qore_owner_check_caller_created_object()) do not count it while \a call_loc, the stack location of
    the call, is the innermost one (the builtin's own code makes the check; qore#8570)
*/
DLLLOCAL void qore_mark_builtin_receiver_frame(const QoreSandboxProvenanceHelper& frame,
        const QoreStackLocation* call_loc);

//! Marks the provenance frame that \a frame applied for the receiver of a call that runs a builtin variant, if the
//! called method is not a builtin class's: a user class that overloads the method inherits the variant (qore#9565)
/** Called once the variant is known.  Such a frame does not count for an object that the builtin code creates for the
    calling code (QoreReceiverCallerCreationScope); the owner checks and qore_caller_no_host_dirs() do not look at the
    mark.  Does nothing for a frame that qore_mark_builtin_receiver_frame() marked
*/
DLLLOCAL void qore_mark_builtin_variant_receiver_frame(const QoreSandboxProvenanceHelper& frame,
        const QoreStackLocation* call_loc);

//! Returns true if \a func is a builtin method of Serializable that serializes its receiver (Serializable::serialize(),
//! Serializable::serializeToData()) (qore#7146)
DLLLOCAL bool qore_serializable_receiver_function(const QoreFunction* func);

//! Marks the provenance frame that \a frame applied for the receiver of the call of \a func, if \a func is a
//! builtin method of Serializable that serializes its receiver (qore#7146)
static inline void qore_mark_serializing_receiver_call(const QoreSandboxProvenanceHelper& frame,
        const QoreFunction* func) {
    if (frame.getContext() && qore_serializable_receiver_function(func)) [[unlikely]] {
        qore_mark_serializing_receiver_frame(frame);
    }
}

//! Returns true if the barrier of a trusted build (SandboxManager::createTrustedBuildCall()) would hide nothing of the
//! calling code: no sandboxed caller recorded by a parse or module load, no sandbox that governs the code or that it
//! acts for, and no restrictions of the calling code that what the code creates would record (qore#7684)
/** For LazySharedValue and LazySharedMap, which run their builder without the barrier only then, so that what it
    creates never takes the sandbox or the restrictions of the caller that needs the value first

    @note anything that the barrier of a trusted build (QoreModuleInitSandboxBarrierHelper with a QoreTrustedBuildTag,
    entered by SandboxBoundCallReference::enterBuild()) hides must make this function false; keep the two in step
*/
DLLLOCAL bool qore_trusted_build_hides_nothing();

//! Returns true and sets \a pgm_id if the code that raises an exception or sets an error now is sandboxed or acts for
//! sandboxed code: the origin that a QoreExceptionOriginScope sets (work that the library does on the async I/O thread
//! for a sandboxed submitter), else qore_caller_is_sandboxed() (qore#7139, qore#7232)
DLLLOCAL bool qore_code_origin_sandboxed(qore_program_id_t* pgm_id);

//! Returns true if the messages about file-system paths are for code that is not given host paths it did not give
/** True if the messages are restricted (qore_msg_restricted()), the calling code is restricted from external
    information (qore_caller_no_external_info()), or the code is sandboxed or acts for sandboxed code
    (qore_code_origin_sandboxed()): such code is given neither the sandbox root nor the paths that a file-system check
    refuses (q_check_path()); the unrestricted host gets them for its diagnostics
*/
DLLLOCAL bool qore_fs_policy_msg_restricted();

//! Sets the origin of the exceptions that the current thread raises while it exists: work that the library does for a
//! sandboxed submitter where no sandbox context is applied, such as a C++ step of an operation on the async I/O thread
//! (qore#7232)
/** Inactive if \a origin_sandboxed is false; costs a thread-local load and store when active, and a branch otherwise
*/
class QoreExceptionOriginScope {
public:
    DLLLOCAL QoreExceptionOriginScope(bool origin_sandboxed, qore_program_id_t origin_pgm_id);
    DLLLOCAL ~QoreExceptionOriginScope();

    DLLLOCAL QoreExceptionOriginScope(const QoreExceptionOriginScope&) = delete;
    DLLLOCAL QoreExceptionOriginScope& operator=(const QoreExceptionOriginScope&) = delete;

    //! the scope of the current thread, or nullptr
    DLLLOCAL static const QoreExceptionOriginScope* current();

    //! the ID of the sandboxed Program, or 0 if it is not known
    qore_program_id_t pgm_id;

private:
    const QoreExceptionOriginScope* previous = nullptr;
    bool active;
};

//! Work that the library does for the submitter of an asynchronous operation where the operation's context is not
//! applied, such as a C++ step on the async I/O thread, while it exists
/** The exceptions are raised for the submitter (QoreExceptionOriginScope), and the refused accesses are counted for the
    thread that submitted the operation and at the sandboxes that governed it (qore#10461).  It holds what it needs of
    the operation, which can be released meanwhile.  Costs two tests for an operation of the host without a sandbox
*/
class QoreSubmitterScope {
public:
    /** @param ctx the operation's context, or empty
        @param host_refusals where the refusals are counted for the thread if the context does not say it, or empty; see
        qore_get_host_async_access_refusals()
    */
    DLLLOCAL QoreSubmitterScope(const std::shared_ptr<const QoreSandboxContext>& ctx,
        const std::shared_ptr<QoreAccessRefusalCounts>& host_refusals);
    DLLLOCAL ~QoreSubmitterScope();

    DLLLOCAL QoreSubmitterScope(const QoreSubmitterScope&) = delete;
    DLLLOCAL QoreSubmitterScope& operator=(const QoreSubmitterScope&) = delete;

private:
    QoreExceptionOriginScope origin;
    std::shared_ptr<const QoreSandboxContext> ctx;
    std::shared_ptr<QoreAccessRefusalCounts> refusals;
    const std::shared_ptr<QoreAccessRefusalCounts>* old_refusals = nullptr;
    const QoreSandboxContext* old_ctx = nullptr;
    //! true if the fields of the thread were set, and the old ones are restored
    bool applied = false;
};

//! Returns true and sets \a mark if an exception in \a xsink was raised by code that is sandboxed or acts for
//! sandboxed code (qore#7139)
/** The mark is \c "[caller Program N] " (\c N the ID of the sandboxed Program of the first such exception, see
    qore_caller_is_sandboxed()), or \c "[caller Program unknown] "; a report of the exceptions starts each line with it
    and escapes the text of the code's choosing (see qore_append_escaped_report_text())
*/
DLLLOCAL bool qore_exception_sandboxed_mark(const ExceptionSink& xsink, QoreString& mark);

//! Marks the last exception in \a xsink as raised for the sandboxed Program \a pgm_id (0 if not known): one whose
//! text sandboxed code stored earlier, such as the error of a Queue (qore#7139)
DLLLOCAL void qore_mark_last_exception_sandboxed(ExceptionSink& xsink, qore_program_id_t pgm_id);

//! Returns true if the first exception in \a xsink was raised by trusted code (QoreException::host_origin), whose
//! paths of the host restricted code gets by their file names: a store that raises the exception again in another
//! thread keeps it with qore_set_last_exception_host_origin() (qore#9181)
DLLLOCAL bool qore_exception_host_origin(const ExceptionSink& xsink);

//! Sets the origin of the last exception in \a xsink: one raised again from the stored text of an exception or of an
//! error that \a host_origin code chose (see qore_exception_host_origin(); qore#9181)
DLLLOCAL void qore_set_last_exception_host_origin(ExceptionSink& xsink, bool host_origin);

//! Takes the first exception from \a xsink as ExceptionSink::getExceptionInfo() does, with its text as it was raised:
//! a store that raises it again in another thread scrubs it there, for the code that receives it (qore#9181)
DLLLOCAL QoreHashNode* qore_exception_take_raw_info(ExceptionSink& xsink);

//! raises an exception whose code and description can have any type, as raiseExceptionArg() raises one with text; takes
//! over the references of the values (qore#9945)
DLLLOCAL void qore_raise_exception_values(ExceptionSink& xsink, QoreValue err, QoreValue desc, QoreValue arg);

//! Returns true and sets \a pgm_id if an exception in \a xsink was raised by code that is sandboxed or acts for
//! sandboxed code: the ID of the sandboxed Program of the first such exception, or 0 (qore#7139)
DLLLOCAL bool qore_exception_sandboxed_origin(const ExceptionSink& xsink, qore_program_id_t& pgm_id);

//! Sets the mark of the first exception in \a xsink if code that is sandboxed or acts for sandboxed code raised it
//! (else \a mark stays empty), and appends its error and description escaped for a log line (qore#7139)
DLLLOCAL void qore_log_exception_text(ExceptionSink& xsink, QoreString& mark, QoreString& err, QoreString& desc);

//! Appends \a text to \a out, converted to UTF-8, with the characters that could end or rewrite the line of a report
//! escaped (qore#7139)
/** Backslash, the C0 and C1 control characters and DEL, the Unicode line and paragraph separators, and the bidirectional
    formatting characters are escaped (\c \\n, \c \\r, \c \\t, \c \\\\, \c \\xNN, \c \\u{NNNN}),
    as are the bytes of invalid UTF-8 and of text that cannot be converted to UTF-8 (\c \\xNN)
*/
DLLLOCAL void qore_append_escaped_report_text(QoreString& out, const QoreString* text);

//! Appends \a text (UTF-8, as the names of files and functions) to \a out escaped as by the variant above
DLLLOCAL void qore_append_escaped_report_text(QoreString& out, const char* text);

//! Appends UTF-8 \a text to \a out with the characters that could end or rewrite a log line escaped (line breaks,
//! the other C0 and C1 control characters except tab, DEL, the Unicode line and paragraph separators and the
//! bidirectional formatting characters), and \c % doubled if \a double_percent (qore#7216)
/** Backslash is not escaped, so text escaped with qore_append_escaped_report_text() is kept as it is
*/
DLLLOCAL void qore_append_line_safe_text(QoreString& out, const char* text, size_t len, bool double_percent);

//! Returns true if the code that calls into the library is restricted from terminal I/O (qore#7140)
/** As qore_caller_restricts_domain(QDOM_TERMINAL_IO), but the terminal is the host's: when the nearest code on the
    stack that is not a module's is trusted host code (a Program that is not sandboxed and whose options allow terminal
    I/O), the provenance of objects and callbacks that restricted code created does not apply, so that the output
    that the host chose (its loggers, its own code called from such an object) is written
*/
DLLLOCAL bool qore_caller_restricts_terminal_io();

// qore_caller_lent_to_restricts_domain(), qore_caller_may_read_external_info() and
// qore_caller_may_receive_host_secrets() are declared in the public header qore/QoreSandboxManager.h

//! returns 1 if the calling code is sandboxed (see qore_caller_is_sandboxed()), 0 if not, and -1 if the governing
//! sandbox cannot be resolved for lack of memory
/** For callers that must fail closed in the other direction than qore_caller_is_sandboxed(): code that marks what
    the calling code creates as shared (which sandboxed code cannot change) treats an unknown caller as trusted, so
    that the object is shared (see qore_caller_creates_shared_objects())
*/
DLLLOCAL int qore_caller_sandbox_state();

//! returns 1 if the calling code is restricted (see qore_caller_is_restricted()), 0 if not, and -1 if the governing
//! sandbox cannot be resolved for lack of memory (qore#7737)
/** As qore_caller_sandbox_state(), for the rules that restrict what code may do; for callers that must fail closed in
    the other direction than qore_caller_is_restricted() (see qore_caller_creates_shared_objects())

    @param pgm_id if not nullptr, set to the ID of the restricted Program found, or 0 if none is found or it is not
    known
*/
DLLLOCAL int qore_caller_restricted_state(qore_program_id_t* pgm_id = nullptr);

//! gives the parse-option restrictions that a Program created now takes from the code on the call stack, whatever
//! code creates it (qore#7860)
/** The functional-domain restrictions of every Program on the call stack (not only of the nearest one: also when
    module or library code between restricted code and the creation creates it), of code compiled in a restricted
    Program that runs in another Program, of the restrictions that module code runs with for a sandboxed caller, of
    the code that started the thread or submitted the work that it runs, and of objects and call references that
    restricted code created.  A Program with PO_NO_CHILD_PO_RESTRICTIONS adds none unless it is restricted
    sandboxed code, as when it creates a Program itself.  The walk stops at a module initialization barrier: the
    initialization of library module code is not a call by the code that loads it, and the code of a trusted build
    (SandboxManager::createTrustedBuildCall()) runs for the Program that created the capability.

    @param restrictions set to the restrictions to add and lock in the new Program
    @param lock set to true if the new Program must lock its restrictions and must not get
    PO_NO_CHILD_PO_RESTRICTIONS: restrictions were found, or the calling code is restricted sandboxed code

    @return 0 if resolved, -1 if the calling code cannot be resolved for lack of memory: the Program must not be
    created (fails closed)
*/
DLLLOCAL int qore_caller_program_creation_restrictions(QoreParseOptions& restrictions, bool& lock);

//! qore_caller_program_creation_restrictions(), and \a positive set to the positive options that every Program whose
//! restrictions count has (qore#8119)
/** A restriction that comes from code that is not one Program (a record, the provenance of an object or call
    reference, a caller that a parse hid, the restrictions that module code runs with) gives no positive options, as
    those of its code are not known (fails closed); \a positive is meaningful only if \a restrictions is not empty
*/
DLLLOCAL int qore_caller_program_creation_restrictions(QoreParseOptions& restrictions, bool& lock,
        QoreParseOptions& positive);

//! returns true if the innermost module initialization barrier of the thread is that of a trusted build
//! (SandboxManager::createTrustedBuildCall()) whose capability library code created: a module that it loads must be
//! library code (qore#7860)
/** Library code builds from the host's configuration only; the walk of the restrictions of the calling code stops at
    the barrier of the build, so a module that is not library code that it loaded would get none
*/
DLLLOCAL bool qore_runtime_in_library_trusted_build();

//! Returns true if the code running on the current thread is restricted, or acts for restricted code (qore#7737)
/** The classification of the rules that restrict what code may do (shared objects, injection, the disclosure of
    process-wide state, private access by reflection, module paths and commands, the marking of the origin of
    exceptions, the per-Program cache, cancellation deferral, the capabilities of trusted code): the code that
    qore_caller_is_sandboxed() looks at, where only a restricting sandbox counts, one that refuses uncontrolled APIs
    (QoreSandboxManager::trustsUncontrolledApis(); a composition is restricting if any member is), and a Program
    sandboxed without a manager (qore_program_is_restricted(), which fails closed).  A restricting sandbox that the
    thread carries (inherited from the code that started it, or of the operation that it continues), and a context or
    provenance frame that restricted code (or code acting for it) captured (QoreSandboxContext::restricted), count
    also where the Program that the code runs in has a trusting manager of its own, which otherwise ends the walk
    (qore#7730).  Code that a trusted (governed) sandbox governs, one that allows uncontrolled APIs
    (SandboxManager::setUncontrolledApiPolicy()), is sandboxed but not restricted: its interrupts, limits, budgets,
    I/O policies and isolation domain still apply
    (qore_caller_is_sandboxed()), as do the rules for process-wide registrations.

    Fails closed: true if the governing sandbox cannot be resolved for lack of memory.

    The walk resolves the sandboxes as for interrupts (QoreSandboxManagerHelper::All): a policy barrier
    (SandboxManager::callWithSystemPolicy(), a capability of SandboxManager::createSystemPolicyCall()) does not hide
    restricted code; only the barrier of a trusted build (SandboxManager::createTrustedBuildCall()) hides the code
    that calls it, whose sandbox does not govern the build, as does the initialization of library code that code that
    is not restricted loads.  The code of a class that restricted code declared is
    restricted wherever it runs (qore_calling_class_is_restricted()).

    @param pgm_id if not nullptr, set to the ID of the restricted Program found, or 0 if none is found or it is not
    known
*/
DLLLOCAL bool qore_caller_is_restricted(qore_program_id_t* pgm_id = nullptr);

//! Returns true if the code that gives the path of the module being loaded is sandboxed (qore_caller_is_restricted())
/** For a parse or module load in another Program, the target is the current Program, but the code that made the call
    gives the path: trusted code that loads a module by its path into a sandboxed Program chose the path itself.  A path
    in a parse directive is given by the Program that the directive is in, whatever code parses it.  Fails closed: a
    state that cannot be told counts as sandboxed.

    @param directive_pgm the Program whose parse directive the load is for, or nullptr for another load
*/
DLLLOCAL bool qore_module_path_chooser_is_restricted(const QoreProgram* directive_pgm);

//! Returns true if the code that calls an external-process or process-control builtin is restricted (qore#7871)
/** True if a governing sandbox that refuses uncontrolled APIs governs the code, resolved as for a filesystem or
    network policy check (a policy barrier, a system-policy capability or a capability frame of trusted code is
    honoured); without such a grant, also if the code is restricted as qore_caller_is_restricted() classifies it (a
    Program restricted without a manager, a restricted context or provenance frame, a hidden restricted caller, the
    class of restricted code; fails closed); under a grant, also if restricted code that the grant does not hide runs:
    the code that calls the builtin, what was entered inside the grant (qore_thread_sandboxed_entered_since() from the
    grant), and the contexts and provenance frames that the policy walk visits under the grant
*/
DLLLOCAL bool qore_caller_restricts_process_control();

//! Refuses a process-control builtin to restricted code (qore#7871, qore#7872)
/** For kill(), the builtins that act on the whole process and the builtins that change settings that every Program
    of the process shares: raises \c PROCESS-ACCESS-DENIED if qore_caller_restricts_process_control() returns true

    @param what the name of the builtin, for the message
    @param xsink for the exception

    @return 0 if the call may proceed, -1 if it is refused (the exception is raised)
*/
DLLLOCAL int qore_check_process_control(const char* what, ExceptionSink* xsink);

//! Returns true if the code that calls the current builtin is the code of a restricted Program (qore#7737)
/** As qore_calling_code_is_sandboxed(), where a Program counts only if qore_program_is_restricted() reports it
    restricted: a Program that a trusted (governed) sandbox governs is not; the code of a class that restricted code
    declared counts as well (qore_calling_class_is_restricted())
*/
DLLLOCAL bool qore_calling_code_is_restricted();

//! Returns true if the values of the process-wide registries that the host configures are refused to the caller
/** The rule of get_app_registry() and get_module_option(): refused to the code of a restricted Program
    (qore_calling_code_is_restricted()), and to the own code of a Program that is called for a sandboxed borrower
    restricted from external information (a lent call), which would hand the value on (qore#8690)
*/
DLLLOCAL bool qore_host_registry_refused();

//! Returns true if the code that runs is the code of a class that restricted code declared (qore#7737)
/** The class context of the code that calls the current builtin (or of the code that runs, outside a builtin): a class
    that restricted code committed (its permanent mark, see qore_class_private::isSandboxDeclared()), or whose source
    Program is restricted now (qore_class_private::isRestrictedCode()); a builtin class is trusted.  The rules that
    restrict what code may do look at it as well as at the Programs on the stack, so that such code stays restricted
    when trusted code calls it with no restricted Program on the stack
*/
DLLLOCAL bool qore_calling_class_is_restricted();

//! Returns true if the calling code is restricted (qore_caller_is_restricted()), restricts a functional domain, or
//! is library code that such code loaded, while it is initialized (qore#7737)
/** As qore_caller_is_untrusted(), for the rules that restrict what code may do: code that a trusted (governed)
    sandbox governs is not untrusted by this test
*/
DLLLOCAL bool qore_caller_is_restricted_or_untrusted();

//! Returns the Program ID of the current executing frame if it is an unsandboxed functional-domain-restricted Program
//! (and not a module's Program), or 0 otherwise; used at object construction time (qore#9015)
DLLLOCAL qore_program_id_t qore_current_frame_domain_restricted_pgm_id();

//! Returns true if the current code is restricted for shared-object checks on an object created by \a creator_pgm_id
//! (qore#9015)
/** Sandboxed callers keep the existing caller-based sandbox rules (qore_caller_is_restricted()).  For unsandboxed
    code restricted only in a functional domain, the gate asks who writes: it refuses writes whose own frame is code
    of a functional-domain-restricted Program unless \a creator_pgm_id matches that exact Program's ID.  A write in
    a library (module) frame stays allowed regardless of its caller, and an object created by a module's Program has
    \a creator_pgm_id == 0 (belongs to no caller).
*/
DLLLOCAL bool qore_caller_is_restricted_for_shared_objects(qore_program_id_t creator_pgm_id = 0);

//! Returns true if \a pgm is restricted for shared-object update scopes and callbacks (qore#7737, qore#9015)
/** Sandboxed Programs (qore_program_is_restricted()) are always restricted.  Unsandboxed module Programs
    (qore_program_is_module_inline()) stay allowed even if they inherited a functional-domain parse option when loaded
    first by a restricted script, using the same module rule as qore_caller_is_restricted_for_shared_objects().
    All other Programs are restricted iff they restrict any functional domain.
*/
DLLLOCAL bool qore_program_is_restricted_for_shared_scope(const QoreProgram* pgm);

// qore_caller_creates_shared_objects(), which returns true if what the calling code creates may be shared by every
// Program (qore_caller_restricted_state() != 1: the code is not restricted, or the governing sandbox cannot be
// resolved; a trusted (governed) sandbox's code creates shared objects, qore#7737), is exported in the public header
// qore/QoreSharedObject.h (qore#7669)

class QoreCallerSandboxHelper;

//! The point of a thread's Program context stack where code opened an update scope of a shared object
/** see qore_thread_program_marker() and qore_thread_sandboxed_entered_since()
*/
struct QoreThreadProgramMarker {
    //! the innermost Program context of the thread when the marker was taken
    const ProgramThreadCountContextHelper* ctx = nullptr;
    //! the sandboxed caller that a parse or module load hid when the marker was taken
    const QoreCallerSandboxHelper* sandboxed_caller = nullptr;
    //! the number of the thread's entries of code compiled in another Program than the one it runs in when the marker
    //! was taken (see qore_thread_push_foreign_code_entry())
    size_t foreign_entries = 0;
    //! the Program that compiled the code that ran in another Program when the marker was taken, if any
    //! (QoreRuntimePoState::code_pgm)
    const QoreProgram* code_pgm = nullptr;
    //! the context of the thread's continued operation when the marker was taken (qore#7737)
    const QoreSandboxContext* sandbox_context = nullptr;
    //! the context that the thread or task inherited when the marker was taken (qore#7737)
    const QoreSandboxContext* inherited_sandbox_context = nullptr;
    //! the number of the class frames that the thread had recorded in its open update scopes when the marker was
    //! taken (qore#7795)
    size_t class_frames = 0;
    //! the thread's count of the entries of restricted code in open update scopes when the marker was taken
    //! (qore#8245; see qore_thread_restricted_entered_since())
    uint64_t restricted_entries = 0;
};

//! Returns the current point of the calling thread's Program context stack
DLLLOCAL QoreThreadProgramMarker qore_thread_program_marker();

//! Opens an update scope of a shared object on the calling thread (qore#7795)
/** While the thread has an open update scope, the class context helpers record the classes of the frames that they
    enter, so that qore_thread_sandboxed_entered_since() counts the code of a class that restricted code declared at
    any depth since the scope opened, not only in the innermost frame; each call is matched by a call of
    qore_thread_shared_update_scope_end() with the marker of the scope, taken before this call
*/
DLLLOCAL void qore_thread_shared_update_scope_begin();

//! Ends an update scope of a shared object on the calling thread (qore#7795)
/** @param marker the marker of the scope (see qore_thread_shared_update_scope_begin()); the class frames recorded
    since it are removed
*/
DLLLOCAL void qore_thread_shared_update_scope_end(const QoreThreadProgramMarker& marker);

//! Returns the number of the class frames that the calling thread has recorded in its open update scopes (qore#7795)
/** For the unit tests
*/
DLLLOCAL size_t qore_thread_scope_class_frame_count();

//! The code that qore_thread_sandboxed_entered_since() counts
enum class QoreEnteredCode : unsigned char {
    //! restricted code (qore_program_is_restricted()): the code of a Program that is only restricted in a functional
    //! domain does not count
    RESTRICTED,
    //! code that may not change shared objects (qore_program_is_restricted_for_shared_scope(), qore#9015): restricted
    //! code and the code of a Program that is restricted in a functional domain
    SHARED_OBJECTS,
    //! code that any sandbox governs, also trusted (governed) code, for the rule of the objects that a process-wide
    //! registration accepted (qore#7882)
    GOVERNED,
};

//! Returns true if the calling thread has entered the code of a restricted Program since \a marker was taken and not
//! left it yet: the thread runs code that restricted code supplied (a callback, a method of a class of a restricted
//! Program, a destructor), or code that such code called
/** A Program counts if qore_program_is_restricted() reports it restricted: code that a trusted (governed) sandbox
    governs changes shared objects as trusted code (qore#7737); code compiled in a restricted Program that runs in
    another Program counts as the code of the restricted Program (qore#7202).  The code of a class that restricted
    code declared counts wherever it runs (qore_calling_class_is_restricted()), also in a frame that was entered since
    \a marker was taken and is lower on the stack, while the thread has an open update scope (qore#7795), and so does
    code that runs under a context of a thread, task or continued operation that records restricted code and that was
    applied since \a marker was taken (qore#7737); a provenance frame does not (the code of the scope's Program that
    runs with it is the scope's code).  Fails closed: true if \a marker is not on the thread's Program context stack
*/
/** @param marker the point of the thread's Program context stack
    @param code the Programs whose code counts; the rule of shared objects by default
*/
DLLLOCAL bool qore_thread_sandboxed_entered_since(const QoreThreadProgramMarker& marker,
        QoreEnteredCode code = QoreEnteredCode::SHARED_OBJECTS);

//! Returns true if restricted code was entered on the calling thread since \a marker was taken in an open update
//! scope, also if that code has returned since (qore#8245)
/** Restricted code is counted as qore_thread_sandboxed_entered_since() counts it while it runs: a restricted Program,
    the code of a class that restricted code declared, code of a restricted Program that runs in another Program, a
    sandbox context or a sandboxed caller that records restricted code.  Only valid for a marker taken while an update
    scope was open (the entries are counted only then); fails closed for a thread with no data
*/
DLLLOCAL bool qore_thread_restricted_entered_since(const QoreThreadProgramMarker& marker);

//! Raises \c SHARED-OBJECT-ERROR if restricted code submits work to a shared object, except in an update scope of the
//! object's own Program that no restricted code was entered in (qore#8245)
/** For ThreadPool::submit(): a host object that an update scope changes for restricted code (a logger appender that
    processes a tenant's event) may hand work to a pool of its own that the same publication froze; the work runs under
    the sandbox that it captures when it is submitted.  Any other restricted caller is refused, as by
    qore_check_shared_object_change(); fails closed

    @return 0 if the submission is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_check_shared_object_submit(const QoreObject* obj, const char* what, ExceptionSink* xsink);

//! Raises an exception if the calling code may not submit work to \a obj, which a process-wide registration accepted
//! (qore#8245)
/** As qore_check_registered_object_change() with QRCK_DATA and no values, except that the shared-object rule that the
    registered-object rule applies first allows the submission in an update scope of the object's own Program that no
    restricted code was entered in, as qore_check_shared_object_submit() does: the pool of a published logger is both
    shared and registered.  The registration rule (code under an isolation domain) is unchanged; fails closed

    @return 0 if the submission is allowed, -1 if an exception was raised
*/
DLLLOCAL int qore_check_registered_object_submit(const QoreObject* obj, const char* what, ExceptionSink* xsink);

//! Returns true if restricted code is on the calling thread's call stack (qore#7635)
/** Code of a Program that qore_program_is_restricted() reports restricted (a sandbox that does not trust its code
    governs it, or it is sandboxed without a manager): the Programs on the call stack are walked as in
    qore_caller_is_sandboxed(), also past a Program whose sandbox trusts its code, and a sandboxed caller that a parse
    or module load hid from the walk (see QoreCallerSandboxHelper) counts if it was restricted.  Code that restricted
    code calls acts for it: a class that it parses or loads is a class of restricted code, also when the sandbox of
    its own Program trusts its code

    The classification of the code that captures a context (QoreSandboxContext::restricted) or marks what it creates:
    as qore_caller_is_restricted(), which fails closed, except that a sandboxed Program whose sandboxes are gone (it was
    deleted) and all trusted its code when they were released does not count as restricted code; the walk goes on past
    it, as while it existed (qore#9373)
*/
DLLLOCAL bool qore_caller_has_restricted_code();

//! Returns the Program of the calling code whose per-Program cache a library class uses (see
//! SandboxManager::setProgramCacheValue())
/** For restricted code (qore_caller_is_restricted()), the innermost restricted Program on the thread's Program
    context stack; for trusted code, also code that a trusted (governed) sandbox governs (qore#7737), the outermost
    Program of the stack (the Program whose code made the call).  Fails closed: nullptr if the calling code is
    restricted but no restricted Program is on the stack (a sandbox inherited by the thread), so that nothing is
    cached for it.  Code compiled in a restricted Program that runs in another Program, and the code that it calls,
    use the cache of the Program that compiled it; nullptr if another restricted Program is on the stack as well, as
    the innermost of the two is not known then (qore#7202)
*/
DLLLOCAL QoreProgram* qore_caller_cache_program();

#ifdef DEBUG
//! Makes the next \a count resolutions of the sandbox that governs the thread in qore_caller_sandbox_state() fail as
//! if no memory could be allocated (debug builds, for tests)
DLLLOCAL void qore_dbg_fail_next_sandbox_resolutions(int count);

//! Returns false while the trusted-only fast path of the caller classification is disabled (qore#7374)
DLLLOCAL bool qore_dbg_sandbox_fast_path_allowed();
//! Counts an answer of the fast path, and pauses it if the thread was armed (qore_dbg_sandbox_fast_path_arm())
DLLLOCAL void qore_dbg_sandbox_fast_path_taken();
//! Counts a classification of the calling code that runs in full
DLLLOCAL void qore_dbg_sandbox_full_check_taken();
//! Makes every classification run in full (true) or lets the fast path answer again (false); returns the old value
DLLLOCAL bool qore_dbg_sandbox_force_full_checks(bool force);
//! Gives the number of answers of the fast path and of classifications that ran in full
DLLLOCAL void qore_dbg_sandbox_check_counts(int64& fast, int64& full);
//! Makes the next answer of the fast path in the given Qore thread pause after it found qore_sandbox_seen_flag not set
DLLLOCAL void qore_dbg_sandbox_fast_path_arm(int tid);
//! Waits until an answer of the fast path is paused; false if the timeout in ms passed first
DLLLOCAL bool qore_dbg_sandbox_fast_path_wait_paused(int64 timeout_ms);
//! Lets a paused answer of the fast path go on, and disarms the pause
DLLLOCAL void qore_dbg_sandbox_fast_path_resume();
//! Clears qore_sandbox_seen_flag, which nothing else ever clears, so that a test can check that a way of sandboxing a
//! Program sets it again (tests only); also forces the full checks (qore_dbg_sandbox_force_full_checks()), so that
//! the sandboxes that exist still govern their code (fails closed)
/** @param exempt if true, the process is exempt from QORE_ASSERT_SANDBOX_SEEN() from now on (for the rest of the
    process); if false, it is not made exempt, so that a test can check that the assertions catch the broken invariant
*/
DLLLOCAL void qore_dbg_sandbox_seen_clear(bool exempt = true);
//! Counts a creation of a QoreSandboxManager
DLLLOCAL void qore_dbg_sandbox_manager_counted();
//! Gives the number of QoreSandboxManager objects created and of calls of qore_program_private::setSandboxedFlag()
DLLLOCAL void qore_dbg_sandbox_setter_counts(int64& managers, int64& marks);

//! Makes the next \a count resolutions of qore_caller_program_creation_restrictions() fail as if no memory could be
//! allocated (debug builds, for tests)
DLLLOCAL void qore_dbg_fail_next_program_creation_restrictions(int count);

//! Makes the next \a count resolutions of the restrictions that an object records for the Programs that its builtin
//! methods create (qore_record_program_creation_restrictions()) fail as if no memory could be allocated (debug builds,
//! for tests; qore#7039)
/** @return the number of the failures injected before that were still pending (qore#8023)
*/
DLLLOCAL int qore_dbg_fail_next_program_creation_records(int count);
//! Makes the next \a count merges of records of the restrictions for the creation of Programs
//! (QoreProgramCreationRecord::merge(), also through mergeOrNone()) fail as if no memory could be allocated (debug
//! builds, for tests; qore#8023)
/** @return the number of the failures injected before that were still pending
*/
DLLLOCAL int qore_dbg_fail_next_program_creation_merges(int count);

//! Makes the next \a count checks of the records of the restrictions for the creation of Programs that leave out the
//! restrictions of a Program (QoreProgramCreationRecord::holds()) fail as if the Program could not be looked up (debug
//! builds, for tests; qore#7039)
/** @return the number of the failures injected before that were still pending (qore#8023)
*/
DLLLOCAL int qore_dbg_fail_next_program_creation_checks(int count);

//! Makes the next \a count records of calls of call references and closures with sandbox provenance fail as if no
//! memory could be allocated (debug builds, for tests; qore#7028)
DLLLOCAL void qore_dbg_fail_next_call_site_records(int count);

//! Makes the next \a count records of method calls whose receiver's provenance was the innermost frame already (a
//! copy of the object whose method runs) fail as if no memory could be allocated (debug builds, for tests; qore#8570)
DLLLOCAL void qore_dbg_fail_next_elided_receiver_records(int count);
//! Makes the next \a count records of the provenance frames that method calls apply for their receivers fail as if no
//! memory could be allocated (debug builds, for tests; qore#9040)
DLLLOCAL void qore_dbg_fail_next_receiver_records(int count);

//! Makes the next \a count evaluations of a QoreCallerCodeMark fail as if the state could not be resolved (debug
//! builds, for tests; qore#9613)
DLLLOCAL void qore_dbg_caller_code_mark_fail_next(int count);

//! Returns the answers of QoreCallerCodeMark for a mark made in this call whose state is not that of the thread in
//! one way each (debug builds, for tests of its fail-closed branches; qore#9613)
DLLLOCAL QoreHashNode* qore_dbg_caller_code_mark_fail_closed(ExceptionSink* xsink);

//! Returns the answers of QoreCallerCodeMark::stackMayReadExternalInfo(), qore_caller_may_read_external_info() and
//! qore_caller_is_sandboxed() for the calling code (debug builds, for the tests that keep them in step; qore#9613)
DLLLOCAL QoreHashNode* qore_dbg_caller_code_mark_state(ExceptionSink* xsink);
#endif

//! returns true if the calling code may have the process load native code that it chose (a binary module from outside
//! the module path)
/** Native code is trusted code: no sandbox governs it.  Trusted code may load it, and code that is not trusted only if
    it may use uncontrolled APIs: neither its options nor any sandbox that governs it forbid them (qore#6776)
*/
DLLLOCAL bool qore_caller_may_load_native_code();

//! returns the domains of \a domain that the code calling a module's user variant that declares them is restricted from
/** As qore_caller_restricts_domain(), but the initialization of library module code is not a call by the code that
    loads the module; only the restricting functional domains are returned, not the positive options (qore#6337)
*/
DLLLOCAL int64 qore_caller_denied_user_domains(int64 domain);

//! returns true if \a pgm is the Program of a library module (one found in the process-wide module path)
/** Only such a module's code acts for its caller: a module that is not library code (one loaded by its path, for
    example) has the restrictions of the Program that loaded it and is calling code (qore#6337)
*/
DLLLOCAL bool qore_program_is_library_module(const QoreProgram* pgm);

//! Makes \a frame the innermost frame of the thread of a call that library code made for a call reference that the
//! code of a library module did not create; returns the previous one, which qore_leave_foreign_call_reference_frame()
//! restores when the frame is popped (qore#9172)
/** The frame of Qore code or of a builtin; qore_builtin_caller_is_library_code() does not count such a call as one
    that library code made (qore#9135)
*/
DLLLOCAL const QoreStackLocation* qore_enter_foreign_call_reference_frame(const QoreStackLocation* frame);

//! Restores the frame returned by qore_enter_foreign_call_reference_frame()
DLLLOCAL void qore_leave_foreign_call_reference_frame(const QoreStackLocation* prev);

//! Returns true if the code that creates a call reference now on the thread of \a td, running in \a pgm, is the user
//! code of a library module, which library code that calls the reference can act for (qore#9172)
/** Only Qore code of a library module in a frame of its own: not builtin code that makes a reference (such as a
    pseudo-method that a borrower's reference calls, or that a thread that a builtin started for a borrower's call
    runs in the library's Program), and not code without a frame (a Program's top-level code)
*/
DLLLOCAL bool qore_creating_code_is_library_code(ThreadData* td, const QoreProgram* pgm);

//! Keeps the code that parses code or loads a module in another Program the caller of what runs there (issue #5659)
/** Parsing code in a Program and loading a module into it (Program::parse(), Program::loadModule(), and their
    variants) switch the thread's current Program to the target Program with a ProgramRuntimeParseContextHelper (or
    one of its variants), which hides the calling Program from sandbox resolution: without this helper, the code that
    runs for the call in the target Program (the initializers of the parsed code, the initialization of the module,
    the module manager's own checks, the Programs created) would be governed as if trusted code had made the call.

    Created before the switch: if the caller is sandboxed (see qore_caller_is_sandboxed()), it records that on the
    thread, so that qore_caller_is_sandboxed() stays true while it exists, and applies the sandbox that governs the
    caller as the provenance of the code that runs (see QoreSandboxProvenanceHelper).  Under a module initialization
    barrier set later (the initialization of library code that the call loads), neither is seen, as for any caller of
    library code (see QoreModuleInitSandboxBarrierHelper). A switch also preserves a caller's restriction on loading
    native code, including one imposed by parse options alone. Inactive if the target Program is the current one.
*/
class QoreCallerSandboxHelper {
public:
    //! Applies the caller's sandbox for a parse or module load in \a target; raises out-of-memory in \a xsink on failure
    DLLLOCAL QoreCallerSandboxHelper(const QoreProgram* target, ExceptionSink* xsink);
    DLLLOCAL ~QoreCallerSandboxHelper();

    //! Returns the helper that was active before this one on the thread
    DLLLOCAL const QoreCallerSandboxHelper* getPrevious() const {
        return previous;
    }

    //! Returns the number of module initialization barriers that were active when the helper was created
    DLLLOCAL size_t getBarrierDepth() const {
        return barrier_depth;
    }

    //! Returns true if restricted code was on the caller's call stack (qore_caller_has_restricted_code()) (qore#7635)
    DLLLOCAL bool isRestricted() const {
        return restricted;
    }

    //! Returns the ID of the sandboxed Program of the caller, or 0 if it is not known (qore#7139)
    DLLLOCAL qore_program_id_t getSandboxedProgramId() const {
        return sandboxed_pgm_id;
    }

    //! Returns the ID of the sandboxed Program whose code requested the parse or module load, or 0 (qore#9004)
    /** See qore_module_load_requester_id(); not that of getSandboxedProgramId() if that Program is only the target of
        an outer switch
    */
    DLLLOCAL qore_program_id_t getRequesterProgramId() const {
        return requester_pgm_id;
    }

    //! Returns the application that the caller acted for (see qore_aio_caller_app_id()), QORE_NO_PROGRAM_ID for none
    /** The host's code that runs in the target Program for the caller acts for it (qore#7148); it is not always the
        application of the sandboxed Program of the caller (getSandboxedProgramId()): the work of a thread that module
        code started, which only the sandbox inherited from the code that started the thread governs, acts for none
    */
    DLLLOCAL qore_program_id_t getAppId() const {
        return app_id;
    }

    //! Returns the functional-domain restrictions of the caller that the switch to the target Program hides
    //! (qore_caller_program_creation_restrictions(); qore#7860)
    DLLLOCAL const QoreParseOptions& getCallerRestrictions() const {
        return caller_restrictions;
    }

    //! Returns the helper with caller restrictions that was active before this one on the thread, if any
    DLLLOCAL const QoreCallerSandboxHelper* getPreviousRestricted() const {
        return previous_restricted;
    }

    //! Returns true if \a pgm is the target Program that the parse or module load switched to, which is still the
    //! current Program in the same Program context: it is not the calling code (qore#7860)
    DLLLOCAL bool isSwitchTarget(const QoreProgram* pgm, const ProgramThreadCountContextHelper* ctx) const {
        return switch_target && pgm == switch_target && ctx == switch_ctx;
    }

    //! Returns the helper that switched to a target Program before this one on the thread, if any
    DLLLOCAL const QoreCallerSandboxHelper* getPreviousSwitch() const {
        return previous_switch;
    }

    DLLLOCAL QoreCallerSandboxHelper(const QoreCallerSandboxHelper&) = delete;
    DLLLOCAL QoreCallerSandboxHelper& operator=(const QoreCallerSandboxHelper&) = delete;

    //! Applies the provenance of a call reference or closure that is called and records the call on the thread
    /** For qore_get_builtin_call_site_program() (qore#7028): the record has the frame of the code that makes the
        call, that code's Program and the Program that the call enters; QoreSandboxProvenanceHelper's destructor pops
        it.  Out of line and cold, so that the call of a reference or closure without provenance does no more than
        before.  A friend of QoreSandboxProvenanceHelper: if the context is already in effect, the helper keeps it off
        the provenance chain (with no previous helper), so that its destructor pops the record

        @param helper the inactive helper of the call
        @param captured the provenance of the reference or closure (referenced; the reference is taken)
        @param callback the reference or closure that is called
    */
    DLLLOCAL static __attribute__((noinline, cold)) void applyCallProvenance(QoreSandboxProvenanceHelper& helper,
        QoreSandboxContext* captured, const ResolvedCallReferenceNode* callback);

    //! Applies a provenance context to an inactive helper (QoreSandboxProvenanceHelper::apply()) in thread \a td
    /** @return true if the helper took the reference to \a captured, false if the same context is already in effect
        and nothing was applied: the caller keeps its reference
    */
    DLLLOCAL static bool applyProvenance(QoreSandboxProvenanceHelper& helper, ThreadData* td,
        QoreSandboxContext* captured);

private:
    QoreSandboxProvenanceHelper provenance;
    const QoreCallerSandboxHelper* previous = nullptr;
    const QoreCallerSandboxHelper* previous_native_load_restriction = nullptr;
    size_t barrier_depth = 0;
    //! the ID of the sandboxed Program of the caller (see qore_caller_is_sandboxed())
    qore_program_id_t sandboxed_pgm_id = 0;
    //! see getRequesterProgramId()
    qore_program_id_t requester_pgm_id = 0;
    bool pushed = false;
    //! see isRestricted()
    bool restricted = false;
    //! the application that the caller acted for (see getAppId())
    qore_program_id_t app_id = 0;
    //! see getCallerRestrictions()
    QoreParseOptions caller_restrictions;
    //! see getPreviousRestricted()
    const QoreCallerSandboxHelper* previous_restricted = nullptr;
    //! true if the helper is the thread's innermost one with caller restrictions
    bool restrictions_pushed = false;
    //! the target Program that the parse or module load switches to, if it is not the current Program
    const QoreProgram* switch_target = nullptr;
    //! the Program context of the thread when the helper was created
    const ProgramThreadCountContextHelper* switch_ctx = nullptr;
    //! see getPreviousSwitch()
    const QoreCallerSandboxHelper* previous_switch = nullptr;
    //! the Program that the restricted callers hidden before belong to (see qore_restricted_callers_owner())
    qore_program_id_t previous_callers_owner = ~(qore_program_id_t)0;
};

//! The generation of the sandbox managers of all Programs: incremented after a manager is set on any Program
/** A thread caches in its Program context that no Program on its context chain has a sandbox manager (see
    ProgramThreadCountContextHelper::sandboxChainClear()); the cache holds only for the generation it was made in.  It
    starts at 1, so that a context's initial generation of 0 is never current.  Removing a manager does not change it:
    a Program without a manager has none afterwards either.
*/
DLLLOCAL extern std::atomic<uint64_t> qore_sandbox_manager_generation;

//! The number of sandbox managers whose interrupt is requested (QoreSandboxManager::requestInterrupt())
/** A cancellation point resolves the sandbox manager that governs the thread only while it is not 0, so that a check
    with no request pending costs no lookup (see qore_check_cancel() and "Cost of a check" in
    design/cooperative-cancellation.md).

    It is never less than the number of managers whose QSB_INTR_REQUESTED bit is set, so it is 0 only while no
    interrupt is requested: requestInterrupt() increments it before it sets the bit (and decrements it again if the bit
    was already set), clearInterrupt() decrements it only after it has cleared a set bit, and the destructor of a
    manager, which does not clear the bit, decrements it if it finds the bit set, when no other thread can request or
    clear the manager's interrupt any more (the manager is reference-counted, and every caller holds a reference).  A
    clear that runs between a request's increment and its setting of the bit finds no bit and leaves the count alone,
    unless the bit was already set: then the clear removes the earlier request's count, and the request sets the bit
    again and keeps its own increment.  If the request set the bit first, such a clear would decrement the
    count before the request incremented it, and a check in between would read 0 while the interrupt of another
    manager is pending.  For a moment it can be higher than the number of set bits by the number of requests and
    clears in progress (a request from its increment until it sets the bit or takes the increment back, a clear from
    its clearing of the bit until its decrement), which only makes a check look up the manager.  All changes are
    seq_cst, as the bit, and requestInterrupt() makes its changes before it wakes the waiting threads: a waiter that
    registers its wait and then reads 0 is woken by the wakeup that follows.
*/
DLLLOCAL extern std::atomic<int> qore_sandbox_interrupt_count;

//! The number of interrupts requested of sandbox managers since the start of the process
/** A thread records it when it starts (qore_get_thread_interrupt_serial()), so that a thread that started after an
    interrupt is known; see qore_sandbox_manager_ops::startInterruptRest()
*/
DLLLOCAL extern std::atomic<uint64_t> qore_sandbox_interrupt_serial;

//! Returns the number of interrupts that had been requested when the current thread or its task was started
DLLLOCAL uint64_t qore_get_thread_interrupt_serial();

#ifdef DEBUG
//! Test hook of the current thread called by QoreSandboxManager::requestInterrupt() between its increment of
//! qore_sandbox_interrupt_count and its setting of the interrupt bit; see dbg_sandbox_interrupt_request_window()
DLLLOCAL extern thread_local constinit void (*qore_sandbox_interrupt_request_hook)(QoreSandboxManager* sm);
#endif

//! Gives the Program of a module (a registered user module, or an AOT module) module lifetime
/** The Program stays allocated (with a dependency reference) until qore_release_module_program_pins(), which
    qore_cleanup() calls once no other thread can run Qore code, so code that calls into the module from another
    Program needs no reference to the Program (see QoreSourceProgramHolder): entering it still fails once its teardown
    has started.  The call is idempotent.
*/
DLLLOCAL void qore_program_set_module_lifetime(QoreProgram& pgm);

//! Returns true if the Program has module lifetime and module lifetime is in effect
/** The Program must be allocated: the caller holds a reference to it, or runs in it.  Returns false once
    qore_release_module_program_pins() has been called
*/
DLLLOCAL bool qore_program_has_module_lifetime(const QoreProgram* pgm);

//! Returns true if \a id is the ID of a Program with module lifetime while module lifetime is in effect
/** Also for a Program that has been deleted, which stays allocated until qore_release_module_program_pins(); takes a
    lock and compares the ID with those of all such Programs, so it is for the paths of errors
*/
DLLLOCAL bool qore_program_id_has_module_lifetime(qore_program_id_t id);

//! true while module lifetime is in effect; see qore_module_lifetime_active()
DLLLOCAL extern std::atomic<bool> qore_module_lifetime_flag;

//! Returns true while module lifetime is in effect: until qore_release_module_program_pins()
/** Read without a lock on every call into module code from another Program
*/
DLLLOCAL inline bool qore_module_lifetime_active() {
    return qore_module_lifetime_flag.load(std::memory_order_acquire);
}

//! Returns the Programs with module lifetime; they stay allocated until qore_release_module_program_pins()
DLLLOCAL void qore_get_module_lifetime_programs(std::vector<QoreProgram*>& pgms);

//! Releases the dependency references of the Programs with module lifetime; called by qore_cleanup() once no other
//! thread can run Qore code, before the binary modules are deleted
DLLLOCAL void qore_release_module_program_pins();

//! Stops the entries into Programs with module lifetime without their thread count, and waits for the threads in such
//! entries to leave them
/** Entering the Program of a module takes neither the Program's lock nor its thread count while module lifetime is in
    effect (see ProgramThreadCountContextHelper::set()): the Program is deleted only by the module manager's cleanup,
    which calls this first, so that every later entry takes the thread count, and the Program's teardown waits for the
    threads in its code as usual.  Each thread counts its own entries, so concurrent calls into a module's code do not
    contend for a lock.  Called by QoreModuleManager::delUser() before it clears the data of the module Programs;
    idempotent
*/
DLLLOCAL void qore_stop_module_uncounted_entries();

//! Closes the Programs with module lifetime to every thread but the calling one, which runs the module cleanup
/** Called by QoreModuleManager::delUser() right after qore_stop_module_uncounted_entries(), before it clears the data
    of the module Programs: a thread outside the threads that qore_cleanup() waits for (the signal thread running a
    handler of a Program that is not a module's, a thread pool or asynchronous I/O thread, a foreign thread) would
    otherwise run module code on data being destroyed.  Such an entry then fails with a \c PROGRAM-ERROR exception.
    The threads that entered a module's Program before are waited for by the cleanup, as before: a thread blocked in
    module code for good keeps the cleanup waiting, which cannot be bounded without destroying data that the thread
    uses; no thread can enter module code anew to prolong the wait.

    The work that the cleanup itself hands to other threads is part of the cleanup, so the Programs stay open to the
    threads that run it: a ThreadPool task that the cleanup thread submits (a destructor that the cleanup runs can
    submit a task and wait for its result, which would otherwise wait forever) and a background thread that it starts,
    and in turn such work of such work (see qore_module_cleanup_delegation() and QoreModuleCleanupDelegateHelper).
    So does an asynchronous I/O operation or a timer that the cleanup thread adds to the asynchronous I/O controller
    (QoreSandboxContext::module_cleanup_delegate): its callbacks run on the controller's workers.  Work handed over by
    any other thread is refused
*/
DLLLOCAL void qore_close_module_programs();

//! Waits until the work that the module cleanup has handed over to the asynchronous I/O controller has ended
/** Called by the module cleanup before it waits for the threads of a module's Program and deletes it, and after each
    stage that can hand over work (destructors that cancel asynchronous I/O operations): such work, counted with
    QoreModuleCleanupWorkFlag, can enter the Program of any module, also one whose teardown barrier
    (AsyncIoControllerPriv::cancelByProgram()) has passed, as the operation is canceled for the cleanup on an I/O
    thread and its onComplete() runs on a callback worker later (qore#6928)
*/
DLLLOCAL void qore_module_cleanup_drain_work();

//! Cancels for the module cleanup the operations and timers of its work that it does not count; returns their number
/** See AsyncIoControllerPriv::cancelModuleCleanupUncounted() (qore#7027); returns 0 if there is no asynchronous I/O
    controller
*/
/** With \a deadline, also the operations that it counts and has not canceled (see
    qore_module_cleanup_deadline_passed()); their names are then appended to \a names, if given
*/
DLLLOCAL size_t qore_async_io_cancel_module_cleanup_uncounted(bool deadline = false,
        std::vector<std::string>* names = nullptr);

//! Returns true once the module cleanup has reached its deadline (see qore_module_cleanup_drain_work())
/** After the deadline, the work of the cleanup cannot start new asynchronous work, and the operations that it submits
    are not waited for (qore#7027)
*/
DLLLOCAL bool qore_module_cleanup_deadline_passed();

//! The kinds of warning of qore_module_cleanup_report_canceled()
enum : int {
    //! the operations that had not ended at the deadline
    QMCRC_AT_DEADLINE = 0,
    //! the operations that had not ended, canceled by a cancel round after the deadline
    QMCRC_PAST_DEADLINE = 1,
    //! an operation that work of the cleanup submitted after the deadline, canceled when an I/O thread admitted it
    QMCRC_SUBMITTED_AFTER_DEADLINE = 2,
};

//! Writes a warning on stderr that names the asynchronous I/O operations of the work of the module cleanup that it
//! canceled at or after its deadline (\a kind: a QMCRC_* value); nothing if \a names is empty (qore#7027)
DLLLOCAL void qore_module_cleanup_report_canceled(int kind, const std::vector<std::string>& names);

//! Reads and validates the QORE_MODULE_CLEANUP_TIMEOUT environment variable; called by qore_init()
DLLLOCAL void qore_init_module_cleanup_timeout();
//! sets the grace period of the handles of handed-over module cleanup work from QORE_MODULE_CLEANUP_HANDOVER_GRACE,
//! unless qore_set_module_cleanup_handover_grace() has set it (qore#7239)
DLLLOCAL void qore_init_module_cleanup_handover_grace();
//! returns true if the current thread runs work of the module cleanup that the cleanup counts (a dispatcher item or
//! a task) (qore#7239)
DLLLOCAL bool qore_module_cleanup_counted_work_running();
//! hands the work of the module cleanup that the current thread runs over to another thread: returns a handle that
//! the cleanup counts until qore_module_cleanup_release_work() releases it, or 0 if the current thread does not run
//! work that the cleanup counts (qore#7239)
/** @param where who takes the handle and where, for the warning of the cleanup if the handle is not released within
    the grace period after its deadline (qore_get_module_cleanup_handover_grace())
*/
DLLLOCAL int64 qore_module_cleanup_hold_work(const std::string& where);
//! releases a handle of qore_module_cleanup_hold_work(); returns false if it was released before, if the cleanup no
//! longer counts it, or for 0 (qore#7239)
DLLLOCAL bool qore_module_cleanup_release_work(int64 id);
//! returns true once the module cleanup has stopped waiting for handles of handed-over work that were not released
//! in time: the modules and their Programs are then left as they are (qore#7239)
DLLLOCAL bool qore_module_cleanup_abandoned();
//! returns true if the given handle of handed-over module cleanup work is held (qore#7239)
DLLLOCAL bool qore_module_cleanup_handle_held(int64 id);
//! returns the number of handles of handed-over module cleanup work that are held (qore#7239)
DLLLOCAL size_t qore_module_cleanup_handle_count();
//! true while the current thread runs a dispatcher item that the module cleanup counts (qore#7239)
DLLLOCAL extern thread_local constinit bool qore_module_cleanup_counted_item_running;

//! the owner of the dispatcher item that the module cleanup counts and that the current thread runs, if any
//! (qore#7239)
DLLLOCAL extern thread_local constinit const std::string* qore_module_cleanup_counted_owner;

//! marks the dispatcher item that the current thread runs as work that the module cleanup counts (qore#7239)
class QoreModuleCleanupCountedWorkScope {
public:
    DLLLOCAL QoreModuleCleanupCountedWorkScope(bool counted, const std::string* owner)
            : prev(qore_module_cleanup_counted_item_running), prev_owner(qore_module_cleanup_counted_owner) {
        if (counted) {
            qore_module_cleanup_counted_item_running = true;
            qore_module_cleanup_counted_owner = owner;
        }
    }

    DLLLOCAL ~QoreModuleCleanupCountedWorkScope() {
        qore_module_cleanup_counted_item_running = prev;
        qore_module_cleanup_counted_owner = prev_owner;
    }

private:
    bool prev;
    const std::string* prev_owner;
};

#ifdef DEBUG
//! Debug-only: re-queues the work items that the dbg_async_io_hold_module_cleanup_work() test hook held
/** \a by names the stage of the module cleanup that releases them, which is written on stderr with their number if
    there are any; with \a end_hold, the hook holds no more items
*/
DLLLOCAL void qore_dbg_release_held_module_cleanup_work(const char* by, bool end_hold);
//! Debug-only: waits until at least \a count handles of handed-over module cleanup work are held, only counting
//! those whose description (who took the handle and where) contains \a where if not null; returns false on timeout
//! (qore#7239)
DLLLOCAL bool qore_dbg_module_cleanup_wait_handles(size_t count, const char* where, int64 timeout_ms);

//! Debug-only: holds the calling ThreadPool task of the module cleanup while the
//! dbg_async_io_hold_module_cleanup_work() test hook holds its work, until the cleanup waits for its work
//! (\a counted) or the hold ends (qore#7027)
DLLLOCAL void qore_dbg_hold_module_cleanup_task(bool counted);

//! Debug-only: the test hook has held a work item: wakes the module cleanup if it waits for its work, which releases
//! it (see qore_module_cleanup_drain_work())
DLLLOCAL void qore_dbg_module_cleanup_work_held();

//! Debug-only: the points of the module cleanup's drain where it releases held test-hook work
enum : int {
    //! before its cancel round: the step results held
    QDMCDP_BEFORE_CANCEL_ROUND = 1,
    //! when it waits after a cancel round: the step results held
    QDMCDP_WAIT_AFTER_CANCEL = 2,
    //! after the scan of the timers in its cancel round: the timer callbacks held
    QDMCDP_AFTER_TIMER_SCAN = 4,
    //! before the Program of a user module that is deleted releases the first of its classes: the timer callbacks held
    QDMCDP_MODULE_CLASS_RELEASE = 8,
    //! after the user modules have been deleted: the timer callbacks held
    QDMCDP_USER_MODULES_DELETED = 16,
};

//! Debug-only: the module cleanup's drain reaches \a point (a QDMCDP_* value); see
//! AsyncIoControllerPriv::dbgModuleCleanupDrainReleases()
DLLLOCAL void qore_dbg_module_cleanup_drain_point(int point);
#endif

//! Returns true if the Programs of the modules are closed (see qore_close_module_programs()) and the calling thread
//! can still enter them: it runs the module cleanup, or work that the cleanup handed over
/** Called by the code that hands work to another thread, in the handing thread (QoreSandboxContext for a ThreadPool
    task and the asynchronous I/O controller, the background operator): the work then enters the Programs of the
    modules as the handing thread can (see QoreModuleCleanupDelegateHelper)
*/
DLLLOCAL bool qore_module_cleanup_delegation();

//! Returns true if \a pgm is the Program of a module and the module cleanup has closed these Programs
/** See qore_close_module_programs(): another thread is refused entry into the Program from then on, unless it runs work
    that the cleanup handed over
*/
DLLLOCAL bool qore_module_program_closed(const QoreProgram* pgm);

//! Returns the number of times that the calling thread was refused entry into the Program of a module because the
//! module cleanup had closed the Programs of the modules to it (see qore_close_module_programs(); qore#6685)
/** A callback whose only failure is a new refusal was refused entry into a module's Program, at any depth (its own
    Program, the Program of the class of the method that it calls, or one that it calls into): the failure is not
    reported (see qore_module_entry_refusals_only())
*/
DLLLOCAL uint64_t qore_module_entry_refusals();

//! Returns true if \a xsink has the refusal of an entry into the Program of a module once the module cleanup has
//! closed them (see qore_module_entry_refusals()), and nothing but such refusals and uses of deleted objects
/** Code that is running when the modules are deleted can meet both: a call that is refused, and code that it runs on
    exit that uses an object deleted with the modules.  \c OBJECT-ALREADY-DELETED is accepted only if the runtime
    raised it, and only beside a refusal.

    A failure with any other exception is reported: it can be one that a callback raised after it caught the refusal,
    or one of its own before code that it ran on exit was refused
*/
DLLLOCAL bool qore_module_entry_refusals_only(ExceptionSink* xsink);
//! Returns true if the calling thread runs work that the module cleanup handed over (QoreModuleCleanupDelegateHelper),
//! not the cleanup itself (qore#7027)
DLLLOCAL bool qore_module_cleanup_handed_over_work();

//! True while the current thread runs a task that the module cleanup counts (ThreadTask::run(), qore#7027)
DLLLOCAL extern thread_local constinit bool qore_module_cleanup_task_running;

//! Keeps the Programs of the modules open to the calling thread while it runs work that the module cleanup handed
//! over, if \a delegate (the result of qore_module_cleanup_delegation() in the handing thread) is true
/** See qore_close_module_programs(); the helpers of a thread nest
*/
class QoreModuleCleanupDelegateHelper {
public:
    DLLLOCAL QoreModuleCleanupDelegateHelper(bool delegate);

    DLLLOCAL ~QoreModuleCleanupDelegateHelper() {
        reset();
    }

    //! Ends the delegation before the helper is destroyed; to be called before the thread's data is deleted
    DLLLOCAL void reset();

    QoreModuleCleanupDelegateHelper(const QoreModuleCleanupDelegateHelper&) = delete;
    QoreModuleCleanupDelegateHelper& operator=(const QoreModuleCleanupDelegateHelper&) = delete;

private:
    ThreadData* td = nullptr;
};


//! Waits on a condition variable until it is signalled, the timeout expires, or the thread is cancelled or interrupted
/** The implementation of QoreCondition::waitWithInterrupt(); a cancellation request
    (@ref qore_cancel_thread()) or program interrupt (@ref QoreSandboxManager::requestInterrupt()) wakes the wait at
    once, also when it is made just before the thread blocks.

    @param cond the condition to wait on
    @param m the mutex, held by the caller; it is held again when this returns
    @param timeout_ms the timeout in milliseconds; negative for no timeout
    @param xsink for the cancellation exception; may be nullptr
    @param operation the operation named in the cancellation exception
    @param before_block if not nullptr, called with \a before_block_arg and the mutex held after the wait is
    registered and the last check for a request, just before the thread blocks (also when the wait cannot be
    registered: then nothing can wake it for what the check reads); if it returns non-zero, the thread does not
    block and QORE_COND_RESULT_SUCCESS is returned.  A thread that sets what the check reads and then wakes the
    waiter with QoreThreadList::wakeCondWaiter() is never lost: either the check sees it, or the wakeup sees the
    registration
    @param before_block_arg the argument of \a before_block

    @return QORE_COND_RESULT_SUCCESS if woken, QORE_COND_RESULT_TIMEOUT on timeout, or QORE_COND_RESULT_INTERRUPTED
    if the thread was cancelled or interrupted (or the condition waker thread could not be started), in which case
    an exception has been raised on \a xsink if it is not nullptr
*/
DLLLOCAL int qore_cond_wait_cancellable(QoreCondition& cond, pthread_mutex_t* m, int64 timeout_ms,
        ExceptionSink* xsink, const char* operation, int (*before_block)(void*) = nullptr,
        void* before_block_arg = nullptr);

//! Waits on a std::condition_variable until it is notified, the deadline passes, or the thread is cancelled or
//! interrupted
/** As qore_cond_wait_cancellable(QoreCondition&, ...) for a std::condition_variable and its std::mutex, whose
    registration for the cancellation wakeup broadcasts with std::condition_variable::notify_all() after holding the
    mutex: a cancellation request or program interrupt wakes the wait at once, also when it is made just before the
    thread blocks (qore#8307).  The wait can return without a notification (as any condition wait), so the caller
    checks its own condition in a loop.

    @param cond the condition to wait on
    @param l the lock of the condition's mutex, held by the caller; it is held again when this returns, whatever the
    result
    @param deadline the time at which the wait times out, or nullptr to wait without a limit
    @param xsink for the cancellation exception; may be nullptr
    @param operation the operation named in the cancellation exception

    @return QORE_COND_RESULT_SUCCESS if woken, QORE_COND_RESULT_TIMEOUT if the deadline has passed, or
    QORE_COND_RESULT_INTERRUPTED if the thread was cancelled or interrupted (or the condition waker thread could not
    be started), in which case an exception has been raised on \a xsink if it is not nullptr
*/
DLLLOCAL int qore_cond_wait_cancellable(std::condition_variable& cond, std::unique_lock<std::mutex>& l,
        const std::chrono::steady_clock::time_point* deadline, ExceptionSink* xsink, const char* operation);

//! Stops the condition waker thread; called when no thread can be waiting any more
DLLLOCAL void qore_stop_cond_waker();

#ifdef DEBUG
//! Test hook called by qore_cond_wait_cancellable() after its final check for a request and before it blocks
DLLLOCAL extern std::atomic<void (*)()> qore_cond_wait_window_hook;
//! called by a thread whose cancellable condition wait has ended, before it checks for a request again, with the mutex
//! held
DLLLOCAL extern std::atomic<void (*)()> qore_cond_wait_woken_hook;
//! Test hook called by qore_cond_wait_cancellable() before it registers a wait that it can register for a wakeup
DLLLOCAL extern std::atomic<void (*)()> qore_cond_wait_register_hook;
#endif

//! Sleeps for the given number of microseconds or until the current thread is cancelled or interrupted
/** @return 0 if the time elapsed, -1 if an exception was raised on \a xsink, or the result of qore_usleep() when
    cancellation is deferred
*/
DLLLOCAL int qore_cancellable_sleep(int64 usecs, ExceptionSink* xsink, const char* operation);

//! Clears all Qore program-level thread-local data on the calling thread without
//! destroying thread registration
/** Called by worker pool threads (ThreadPool, AsyncIoController) between tasks to
    prevent thread-local data from leaking between unrelated operations on the same
    worker thread.

    Clears (for the calling thread only):
    - The thread-local hash (tld) for all QorePrograms this thread has data in
    - All global thread_local variable values (ThreadData::tlvmap)
    - Thread resources
    - The scoped values that the work left (see QoreScopedThreadValue.h)

    Unlike delete_thread_local_data(), this does not unregister the thread from any
    QoreProgram or set the finalizing flag — the thread continues to be available for
    new tasks.  While it releases the thread_local values, the destructors it runs cannot assign the
    thread's thread_local variables, as at the end of a thread (see thread_local_vars_finalizing());
    the values assigned while the other data is cleared are released afterwards.
*/
DLLLOCAL void clear_all_program_thread_local_data();

//! Frees all program thread-local data hashes of the calling worker thread before it signals its stop (qore#10250)
/** Like clear_all_program_thread_local_data(), except that it also frees the empty QoreHashNode entries in
    ThreadProgramData::tld_map and unregisters the thread from each Program family root, so that a caller waiting for
    ThreadPool::stop() / ThreadPool::stopWait() sees no worker thread-local hashes left behind before end_thread_data()
    runs.
*/
DLLLOCAL void free_all_program_thread_local_data();

//! Releases the values stored after clear_all_program_thread_local_data(), if there are any
/** For a worker that can run %Qore code once more before its next task: a thread exit handler, the destructors of a
    Program that is released, or a logger.  The next task then does not find the values that this code stored.
*/
DLLLOCAL void clear_late_thread_local_data();

//! Checks that the code of the current Program can save thread-local data
/** While the thread releases values, the code of a Program that saved values in too many passes of the release cannot
    save more (see QoreReleaseBound).

    @return 0 = OK, 1 = refused without an exception (between two tasks of a pool worker, qore#7398), -1 = refused:
    \c DESTRUCTOR-ERROR was raised in \a xsink
*/
DLLLOCAL int qore_check_save_thread_data(ExceptionSink* xsink);
//! Checks that the code of the current Program can take a thread resource whose cleanup can run Qore code
/** While the thread releases values, the code of a Program that stored values in too many passes of the release cannot
    take more (see QoreReleaseBound).  To be called before the resource is taken.

    @param xsink for \c THREAD-RESOURCE-ERROR
    @param what what is refused, for the message

    @return 0 = OK, -1 = refused: an exception was raised in \a xsink
*/
DLLLOCAL int qore_check_set_thread_resource(ExceptionSink* xsink, const char* what = "set a thread resource");

//! Sets a thread resource whose cleanup can run Qore code; what the cleanup sets is counted for the resource's owner
/** set_thread_resource() sets a resource without an owner (a lock, for example, whose cleanup sets nothing)
*/
DLLLOCAL void qore_set_owned_thread_resource(AbstractThreadResource* atr);

class AbstractQoreThreadResource;

//! As qore_set_owned_thread_resource(), for an object, whose cleanup() method can run in a Program of its own
/** @param r the resource
    @param xsink see qore_class_private::getCleanupProgramId(); the resource is not set if an exception is raised
*/
DLLLOCAL void qore_set_object_thread_resource(AbstractQoreThreadResource* r, ExceptionSink* xsink);

//! identifies a Datasource or a DatasourcePool in the threads whose last commit with it failed (qore#9799), or that
//! lost a transaction with its connection
/** A pool gives its identity to its connections, as a thread can get another connection for its next call.  A thread
    refers to the identity weakly, so neither a deleted datasource nor a thread that ends leaves anything behind, and
    a new datasource at the same address is not taken for the deleted one
*/
typedef std::shared_ptr<const char> qore_ds_identity_t;

//! records that a commit of the current thread failed
DLLLOCAL void qore_thread_set_failed_commit(const qore_ds_identity_t& ds);
//! returns true if a commit of the current thread failed and the thread did nothing with the datasource since
DLLLOCAL bool qore_thread_has_failed_commit(const qore_ds_identity_t& ds);
//! the current thread ended or repeated the work of a failed commit, if there was one
DLLLOCAL void qore_thread_clear_failed_commit(const qore_ds_identity_t& ds);

//! records that a transaction of the current thread was lost with the connection
/** A pool takes a lost connection back at once, and the next call of the thread gets another one, so the state belongs
    to the thread and not to the connection.  It ends with a rollback, with a commit, which is refused, when the
    application closes the datasource, and with the thread or the task of a thread of a thread pool
*/
DLLLOCAL void qore_thread_set_lost_transaction(const qore_ds_identity_t& ds);
//! returns true if a transaction of the current thread was lost and the thread has not ended it yet
DLLLOCAL bool qore_thread_has_lost_transaction(const qore_ds_identity_t& ds);
//! the current thread ended the lost transaction, if there was one
DLLLOCAL void qore_thread_clear_lost_transaction(const qore_ds_identity_t& ds);

//! Returns the key of the count of the governed code that the thread runs in a QoreReleaseBound, or 0 if there is none
/** For the constructor of a Program that governed code creates
*/
DLLLOCAL uint64_t qore_release_creator_key();
DLLLOCAL void parse_cond_push(bool mark = false);
DLLLOCAL bool parse_cond_else();
DLLLOCAL bool parse_cond_can_else(const QoreProgramLocation* loc);
DLLLOCAL void parse_cond_mark_else();
DLLLOCAL bool parse_cond_has_else();
DLLLOCAL bool parse_cond_pop(const QoreProgramLocation* loc);
DLLLOCAL bool parse_cond_test(const QoreProgramLocation* loc);
DLLLOCAL void push_parse_options(const QoreProgramLocation* loc);
DLLLOCAL void parse_try_module_inc();
DLLLOCAL bool parse_try_module_dec(const QoreProgramLocation* loc);
DLLLOCAL unsigned parse_try_module_get();
DLLLOCAL void parse_try_module_set(unsigned c);

DLLLOCAL void parse_push_name(const char* name);
DLLLOCAL std::string parse_pop_name(std::string& path);

DLLLOCAL void parse_push_ns_name(const char* name);
DLLLOCAL std::string parse_pop_ns_name(std::string& path);

DLLLOCAL std::string get_ns_path(const char* name);

DLLLOCAL void set_module_context(QoreModuleContext* qmc);
DLLLOCAL QoreModuleContext* get_module_context();
DLLLOCAL QoreModuleDefContext* set_module_def_context(QoreModuleDefContext* qmd);
DLLLOCAL QoreModuleDefContext* get_module_def_context();
//! declares the name of the module being defined at \a loc, the location of its declaration (see
//! QoreUserModuleDefContextHelper::setNameInit())
DLLLOCAL void parse_set_module_def_context_name(const QoreProgramLocation* loc, const char* name);
DLLLOCAL const char* set_module_context_name(const char* n);
DLLLOCAL const char* get_module_context_name();
//! Returns the module recorded as the owner of a class, method or class constant created now: the owner that a binary
//! module sets with QoreClassOwnerModuleHelper (qore#7858), in the module context and Program in which it set it, or
//! the module of the context (get_module_context_name())
DLLLOCAL const char* qore_get_new_member_owner_module();
DLLLOCAL const char* set_module_context_path(const char* p);
DLLLOCAL const char* get_module_context_path();

//! the declaration state of the init function of a binary module that runs on the thread (qore#7832)
/** see qore_module_declare_enforced_domains(); a frame of its own for each module initialization, so that a module that
    an init function loads does not see the declaration of the module that loads it
*/
struct QoreModuleInitEnforcementFrame {
    //! the feature name of the module
    const char* feature;
    //! the declared restriction classes
    int64 enforced = 0;
    //! true once the module has declared
    bool declared = false;
    //! true once a builtin class or builtin function variant was created in the frame
    bool created = false;

    DLLLOCAL QoreModuleInitEnforcementFrame(const char* feature) : feature(feature) {
    }
};

//! makes a module initialization frame current on the thread while a binary module's init function runs (qore#7832)
/** The default enforced restriction classes of the builtins created in it are 0 until the module declares them
*/
class QoreModuleInitEnforcementHelper {
public:
    DLLLOCAL QoreModuleInitEnforcementHelper(QoreModuleInitEnforcementFrame& frame);
    DLLLOCAL ~QoreModuleInitEnforcementHelper();

    QoreModuleInitEnforcementHelper(const QoreModuleInitEnforcementHelper&) = delete;
    QoreModuleInitEnforcementHelper& operator=(const QoreModuleInitEnforcementHelper&) = delete;

private:
    QoreModuleInitEnforcementFrame* old_frame;
    int64 old_enforced;
    const char* old_context;
    bool active;
};

//! returns the default enforced restriction classes of a builtin class or builtin function variant created now on the
//! thread, and records in the current module initialization frame that a builtin was created (qore#7832)
/** 0 outside a module initialization that declared classes and outside a QoreModuleEnforcementScope, and for a
    builtin created in another module context than the one that the initialization or the scope started in (fail
    closed)

    Not inlined: called once for each builtin variant made, from the member initializers of many constructors, and once
    for each builtin class made (QoreClass.cpp), in module initialization, not a hot path; inlined there, its copies
    took GCC's unit growth budget of the single compilation unit (--param inline-unit-growth) from hot inline candidates
    (qore#7832: qore_var_rwlock_priv::unlock() into AutoVLock::del(), +5 Ir on a member write)
*/
DLLLOCAL QORE_INTERN_NOINLINE int64 qore_module_take_ambient_enforced_domains();

//! makes \a enforced the default enforced restriction classes of the builtins created on the thread, outside any
//! module initialization frame, for a QoreModuleEnforcementScope; \a active is false if the thread has no data
DLLLOCAL void qore_module_enforcement_push_scope(int64 enforced, void*& old_frame, int64& old_enforced,
        const char*& old_context, bool& active);
//! restores what qore_module_enforcement_push_scope() replaced
DLLLOCAL void qore_module_enforcement_pop_scope(void* old_frame, int64 old_enforced, const char* old_context);

//! applies the restriction classes \a enforced to the builtins that the thread creates while the object exists, in the
//! current module context (the core's own builtins: every class, as they run no foreign code; qore#7832)
class QoreModuleEnforcementDefaultHelper {
public:
    DLLLOCAL QoreModuleEnforcementDefaultHelper(int64 enforced) {
        qore_module_enforcement_push_scope(enforced, old_frame, old_enforced, old_context, active);
    }

    DLLLOCAL ~QoreModuleEnforcementDefaultHelper() {
        if (active) {
            qore_module_enforcement_pop_scope(old_frame, old_enforced, old_context);
        }
    }

    QoreModuleEnforcementDefaultHelper(const QoreModuleEnforcementDefaultHelper&) = delete;
    QoreModuleEnforcementDefaultHelper& operator=(const QoreModuleEnforcementDefaultHelper&) = delete;

private:
    void* old_frame;
    int64 old_enforced;
    const char* old_context;
    bool active;
};

//! returns the restriction classes (QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS) that the sandboxes that govern the
//! code running on the thread restrict (qore#7832)
/** FILESYSTEM if a governing manager's file-system policy restricts (QoreSandboxManager::filesystemRestricts()),
    NETWORK if its network policy does (networkRestricts()); sandboxes have no process policy.  The managers are
    resolved as for qore_thread_sandbox_allows_uncontrolled_apis(), with the restriction of the code (a trusted
    manager of a Program does not end the walk, qore#8947): \a policy true honours a policy barrier and a
    system-policy capability of trusted code.  0 when no sandbox manager exists (qore#7374).  Allocates nothing
*/
DLLLOCAL int64 qore_thread_sandbox_uncontrolled_api_restricted_classes(bool policy);

//! returns -1 if the sandboxes that govern the code running on the thread refuse uncontrolled APIs, otherwise the
//! restriction classes that they restrict (qore#7832)
/** One walk of the governing managers for the answers of qore_thread_sandbox_allows_uncontrolled_apis() and
    qore_thread_sandbox_uncontrolled_api_restricted_classes(), for the per-call check of an uncontrolled API, with the
    restriction of the code as qore_thread_sandbox_allows_uncontrolled_apis() resolves it by default: a trusted
    manager of a Program does not end the walk, and the work that such code continues for restricted code is refused
    them (qore#8947).  0 on a thread that %Qore does not know, as those functions answer there, and when no sandbox
    manager exists (qore#7374).
    Allocates nothing.  Policy checks use qore_sandbox_uncontrolled_api_state(), which applies the fail-closed rule
    of an unresolved policy as qore_sandbox_allows_uncontrolled_apis() does

    @param policy true to honour a policy barrier and a system-policy capability of trusted code
    @param found if not nullptr, set to true if the walk visited a manager, as for
    qore_thread_sandbox_allows_uncontrolled_apis()
    @param past_trusting true (the default) to resolve the restriction of the code as described above; false for the
    sandbox of the code alone, where a Program's own manager that governs alone ends the walk also if it trusts
    uncontrolled APIs, and the work that the code continues for restricted code is not refused (the raw datasource
    policy, an I/O policy of the code's own sandbox: qore_thread_sandbox_allows_raw_datasources())
*/
DLLLOCAL int64 qore_thread_sandbox_uncontrolled_api_state(bool policy, bool* found = nullptr,
        bool past_trusting = true);

//! returns -1 if the sandboxes that govern the calling code refuse uncontrolled APIs, otherwise the restriction
//! classes that they restrict (qore#7832)
/** Resolved as qore_sandbox_allows_uncontrolled_apis() resolves the governing managers for \a purpose, with its
    fail-closed rule (issue #6942): the code of a Program that a policy governs whose policy cannot be resolved is
    refused uncontrolled APIs (-1).  Allocates nothing
*/
DLLLOCAL int64 qore_sandbox_uncontrolled_api_state(QoreSandboxManagerHelper::Purpose purpose);

//! returns true if \a pgm is the Program of a library module that its module header trusts with uncontrolled APIs: it
//! is trusted with the restriction classes that they reach (qore#7832)
DLLLOCAL bool qore_program_trusts_uncontrolled_apis(const QoreProgram* pgm);

//! returns the restriction classes that the code of \a code_pgm is relieved of for uncontrolled APIs at run time
//! (qore#7832)
/** For the Program of a library module that its header trusts with uncontrolled APIs: the classes that its own Program
    has (inherited from the code that loaded the module first) and that the restrictions that its code inherits from
    its caller do not impose (for a sandboxed caller, whose restrictions are composed with the module's, only the
    file-system and network classes, which module code takes from its own Program); 0 for any other Program, and for
    code that another Program compiled (qore#7202)
*/
DLLLOCAL int64 qore_uncontrolled_api_library_relief(const QoreProgram* code_pgm, bool with_capability = true);

//! returns the names of the restriction classes in \a classes, for an error message (qore#7832)
DLLLOCAL std::string qore_uncontrolled_api_class_desc(int64 classes);

//! returns the note of an error message for the restriction classes \a implied_denied that refuse an uncontrolled API
//! whose runtime does not enforce them, or an empty string if there are none (qore#7832)
DLLLOCAL std::string qore_uncontrolled_api_denial_note(int64 implied_denied);

DLLLOCAL void parse_set_try_reexport(bool tr);
DLLLOCAL bool parse_get_try_reexport();

DLLLOCAL void set_thread_tz(const AbstractQoreZoneInfo* tz);
DLLLOCAL const AbstractQoreZoneInfo* get_thread_tz(bool& set);
DLLLOCAL void clear_thread_tz();

DLLLOCAL ThreadProgramData* get_thread_program_data();
//! returns the Program data of the current thread, or nullptr for a thread unknown to Qore
DLLLOCAL ThreadProgramData* get_thread_program_data_if_any();
DLLLOCAL ThreadLocalProgramData* get_thread_local_program_data();

//! Ensures td->tlpd is set for td->current_pgm.
/** ProgramRuntimeParseContextHelper sets td->current_pgm without setting
    td->tlpd. If ProgramThreadCountContextHelper is subsequently called
    with the same program, it's a no-op and td->tlpd stays null. This
    function bridges that gap by calling setThreadVarData() directly when
    td->current_pgm is set but td->tlpd is null.
*/
DLLLOCAL void thread_ensure_local_program_data();

DLLLOCAL int thread_ref_set(const lvalue_ref* r);
DLLLOCAL void thread_ref_remove(const lvalue_ref* r);

//! Checks whether resolving a reference in the current thread can raise an exception before its lvalue is reached
/** This makes the checks of RuntimeReferenceHelperBase without changing the thread's state: it enters no Program and
    does not add the reference to the thread's references being resolved (qore#7264)

    @param pgm the reference's Program (lvalue_ref::pgm)
    @param r the reference
    @param xsink for the exception of the stack check

    @return 1 if the resolution can raise nothing before its lvalue: the reference's Program is the one that the thread
    runs (entering it does nothing), the stack is within its limit and the reference is not being resolved by the
    thread; 0 if the Program would have to be entered or the reference is being resolved (the caller resolves it with
    RuntimeReferenceHelper, which raises the exception if any); -1 if \c STACK-LIMIT-EXCEEDED was raised in \a xsink,
    as RuntimeReferenceHelper would raise it
*/
DLLLOCAL int qore_reference_resolution_check(const QoreProgram* pgm, const lvalue_ref* r, ExceptionSink* xsink);

//! Starts the resolution of a reference whose lvalue needs neither its Program to be entered nor its object context
/** For the fast read of a reference (qore_local_reference_eval(), qore#7268): this makes the checks of
    RuntimeReferenceHelperBase as qore_reference_resolution_check() does, and if they pass, adds the reference to the
    thread's references being resolved, as RuntimeReferenceHelperBase does; the caller removes it with
    thread_ref_remove() when it has read the lvalue.  Neither the Program nor the object context are entered: the
    caller must use the lvalue only in ways that depend on neither, or resolve the reference with
    RuntimeReferenceHelper instead (after removing it).

    @param pgm the reference's Program (lvalue_ref::pgm)
    @param r the reference
    @param xsink for the exception of the stack check

    @return 1 if the reference was added; 0 if the Program would have to be entered or the reference is being resolved
    (nothing is changed, and the caller resolves the reference with RuntimeReferenceHelper, which raises the exception
    if any); -1 if \c STACK-LIMIT-EXCEEDED was raised in \a xsink, as RuntimeReferenceHelper would raise it

    Throws std::bad_alloc, with nothing changed, if the reference cannot be added, as RuntimeReferenceHelper does
*/
DLLLOCAL int qore_reference_fast_resolution_enter(const QoreProgram* pgm, const lvalue_ref* r, ExceptionSink* xsink);

// pushes a new argv reference counter
DLLLOCAL void new_argv_ref();

// increments the parse argv reference counter
DLLLOCAL void inc_argv_ref();

// pushes an "ignore numeric reference" context
DLLLOCAL void push_ignore_numeric_argv_ref();

// pops an "ignore numeric reference" context
DLLLOCAL void pop_ignore_numeric_argv_ref();

// increments the parse argv reference counter for numeric references (ex: $1)
DLLLOCAL void inc_numeric_argv_ref();

// gets the parse argv reference counter and pops the context
DLLLOCAL int get_pop_argv_ref();

//! The state of a thread that the scanner and the grammar actions of a parse keep
struct QoreParseThreadState {
    //! the argv reference counts of the functions and closures in parsing, innermost last
    std::vector<int> argv_stack = {0};
    //! the count of the open contexts that ignore numeric references
    int argv_ignore = 0;
    //! the names of the classes in parsing, innermost last
    std::vector<std::string> class_names;
    //! the names of the namespaces in parsing, outermost first: the path of the classes and namespaces declared
    std::vector<std::string> ns_names;
};

//! Exchanges the parse state of the current thread with the given state
DLLLOCAL void swap_parse_thread_state(QoreParseThreadState& state);

//! Gives a parse a new parse state of the thread and restores the previous one when the parse ends
/** The scanner pushes argv reference contexts, class names and namespace names that only grammar actions remove (a
    closure, the code of a map or select, a class or namespace declaration that was not completed), so a parse that
    ends with a parse error can leave them in the state of the thread; they must not change how another parse on the
    same thread counts the argv references of its functions, nor the paths of its classes and namespaces, and a parse
    that starts in a parse, such as the parse of a module that a directive loads, must not change the state of the
    parse that it is in (qore#9184)
*/
class ParseThreadStateScope {
public:
    DLLLOCAL ParseThreadStateScope() {
        swap_parse_thread_state(saved);
    }

    DLLLOCAL ~ParseThreadStateScope() {
        swap_parse_thread_state(saved);
    }

    ParseThreadStateScope(const ParseThreadStateScope&) = delete;
    ParseThreadStateScope& operator=(const ParseThreadStateScope&) = delete;

private:
    QoreParseThreadState saved;
};

DLLLOCAL int set_constant(ConstantEntry* ce);
DLLLOCAL void remove_constant(ConstantEntry* ce);

DLLLOCAL QoreAbstractModule* set_reexport(QoreAbstractModule* m, bool current_reexport, bool& old_reexport);
DLLLOCAL void set_reexport(QoreAbstractModule* m, bool reexport);
//! returns the module that this thread is loading, whose directives are parsed (see ModuleReExportHelper), or nullptr
DLLLOCAL QoreAbstractModule* get_reexport_module();

DLLLOCAL void parseSetCodeInfo(const char* parse_code, const QoreTypeInfo* returnTypeInfo,
        const AbstractQoreFunctionVariant* variant, const char*& old_code, const QoreTypeInfo*& old_returnTypeInfo,
        const AbstractQoreFunctionVariant*& old_variant);
DLLLOCAL void parseRestoreCodeInfo(const char* parse_code, const QoreTypeInfo* returnTypeInfo,
        const AbstractQoreFunctionVariant* variant);
// sets the new type and returns the old
DLLLOCAL const QoreTypeInfo* saveReturnTypeInfo(const QoreTypeInfo* returnTypeInfo);
DLLLOCAL const QoreTypeInfo* saveReturnTypeInfo(void* thread_data_ptr, const QoreTypeInfo* returnTypeInfo);
DLLLOCAL const QoreTypeInfo* getReturnTypeInfo();

DLLLOCAL const QoreTypeInfo* parse_get_return_type_info();

DLLLOCAL QoreProgram* get_set_program_call_context(QoreProgram* new_pgm);
DLLLOCAL void set_program_call_context(QoreProgram* new_pgm);
//! get_set_program_call_context() with the current thread's data (qore_get_thread_data(); qore#5725)
DLLLOCAL QoreProgram* get_set_program_call_context(void* thread_data_ptr, QoreProgram* new_pgm);
//! set_program_call_context() with the current thread's data (qore_get_thread_data(); qore#5725)
DLLLOCAL void set_program_call_context(void* thread_data_ptr, QoreProgram* new_pgm);
//! qore_get_call_program_context() with the current thread's data (qore_get_thread_data(); qore#5725)
DLLLOCAL QoreProgram* qore_get_call_program_context(void* thread_data_ptr);

// issue #3242: make sure we can temporarily set any current lvar stack to nullptr when parsing out of order
class LVarStackBreakHelper {
public:
    DLLLOCAL LVarStackBreakHelper();
    DLLLOCAL ~LVarStackBreakHelper();

private:
    VNode* vnode;
};

class ProgramCallContextHelper {
public:
    DLLLOCAL ProgramCallContextHelper(QoreProgram* new_pgm);
    //! as the constructor above, with the current thread's data (qore_get_thread_data(); qore#5725)
    DLLLOCAL ProgramCallContextHelper(void* thread_data_ptr, QoreProgram* new_pgm);
    DLLLOCAL ~ProgramCallContextHelper();

private:
    QoreProgram* pgm;
};

//! Sets the call Program context of the thread to its current Program, as CodeContextHelperBase does for the body of
//! user code without a class or an object, if it is not that already (qore#7394)
/** @param thread_data_ptr the current thread's data (get_thread_data_for_native_calls()); if it is nullptr, it is
    looked up and returned in it
    @param old set to the call Program context replaced, if it was replaced

    @return true if the call Program context was replaced
*/
DLLLOCAL bool qore_set_function_call_program_context(void*& thread_data_ptr, QoreProgram*& old);

//! Restores the call Program context that qore_set_function_call_program_context() replaced
/** @param thread_data_ptr the current thread's data, as qore_set_function_call_program_context() returned it
    @param old the call Program context that it replaced
*/
DLLLOCAL void qore_restore_function_call_program_context(void* thread_data_ptr, QoreProgram* old);

//! Sets the call Program context of the body of a plain function that a fast call path runs in another Program
/** A call of user code runs the body of a plain function with the call Program context of the Program it runs in
    (CodeContextHelperBase, qore#7394); the fast call paths that run the body without that call (the runtime
    fast-call helpers, the native cross-module calls of AOT code and the inline calls of the IR interpreter) set it
    with this helper when the call entered another Program, and restore the caller's when it is destroyed, also on an
    exceptional exit.  It takes the call Program context as CodeContextHelperBase does: the current Program, which
    the call has entered, written only if the thread does not have it already.  A call within one Program keeps the
    caller's, which is that Program already, as the code of the caller runs with it (that is the rule this enforces),
    so that the fast calls within a Program make no thread-local lookup for it.  The helper is a local of the runtime:
    native code does not know its size (see CalleeContextHelper, which it does)
*/
class QoreFunctionCallProgramContextHelper {
public:
    //! \a exec_pgm is the Program that the call entered, \a caller_pgm the one it was made from
    /** @param thread_data_ptr the current thread's data, if the caller has it (CalleeContextHelper::getThreadData()),
        so that neither the switch nor the restore makes a thread-local lookup; otherwise nullptr
    */
    DLLLOCAL QoreFunctionCallProgramContextHelper(QoreProgram* exec_pgm, QoreProgram* caller_pgm,
            void* thread_data_ptr = nullptr) : td(thread_data_ptr) {
        if (exec_pgm && exec_pgm != caller_pgm) {
            switched = qore_set_function_call_program_context(td, old);
        }
    }

    //! restores the caller's call Program context, also on an exceptional exit
    DLLLOCAL ~QoreFunctionCallProgramContextHelper() {
        if (switched) {
            qore_restore_function_call_program_context(td, old);
        }
    }

    QoreFunctionCallProgramContextHelper(const QoreFunctionCallProgramContextHelper&) = delete;
    QoreFunctionCallProgramContextHelper& operator=(const QoreFunctionCallProgramContextHelper&) = delete;

private:
    //! the current thread's data
    void* td;
    QoreProgram* old = nullptr;
    bool switched = false;
};

class ModuleReExportHelper {
protected:
    QoreAbstractModule* m;
    bool reexport;

public:
    DLLLOCAL ModuleReExportHelper(QoreAbstractModule* mi, bool reexp);
    DLLLOCAL ~ModuleReExportHelper();
};

class QoreParseCountContextHelper {
protected:
    unsigned count;

public:
    DLLLOCAL QoreParseCountContextHelper() : count(parse_try_module_get()) {
        parse_try_module_set(0);
    }

    DLLLOCAL ~QoreParseCountContextHelper() {
        parse_try_module_set(count);
    }
};

//! Pushes a location on the current thread's call stack for the helper's lifetime
/** Other threads can read the stack as soon as the location is pushed (get_all_thread_call_stacks()), so the
    location must be fully constructed by then, and must stay intact until it has been popped again.

    Declare the helper as the LAST member of the location's class.  Members are constructed in declaration order,
    after the class's vtable is in place, and destroyed in reverse order, so the helper pushes the location only
    once every member that its virtual methods read has been initialized, and pops it before any of them is
    destroyed.  As a base class it would do both too early: it would push the location before the derived class's
    members were constructed, while calls to its virtual methods still resolved to the abstract base class, and it
    would pop the location only after those members had been destroyed.
*/
class QoreProgramStackLocationHelper {
public:
    //! \a frame_pgm, if not nullptr, is the Program recorded for the frame, otherwise the current Program
    DLLLOCAL QoreProgramStackLocationHelper(QoreStackLocation* stack_loc, const AbstractStatement*& current_stmt,
            QoreProgram*& current_pgm, QoreProgram* frame_pgm = nullptr) :
        stack_loc(update_get_runtime_stack_location(stack_loc, current_stmt, current_pgm, frame_pgm)) {
    }

    DLLLOCAL ~QoreProgramStackLocationHelper() {
        update_runtime_stack_location(stack_loc);
    }

protected:
    //! Tag of the constructor for the location of an external module
    struct ExternalLocation {};

    //! Pushes the location of an external module, which may not be fully constructed yet
    DLLLOCAL QoreProgramStackLocationHelper(QoreStackLocation* stack_loc, const AbstractStatement*& current_stmt,
            QoreProgram*& current_pgm, ExternalLocation) :
        stack_loc(update_get_runtime_external_stack_location(stack_loc, current_stmt, current_pgm)) {
    }

    const QoreStackLocation* stack_loc;
};

//! Internal base for all libqore QoreStackLocation implementations (zero data members, no ABI impact on public
//! QoreStackLocation / QoreExternalStackLocation; qore#9219).
class QoreInternalStackLocation : public QoreStackLocation {
public:
    //! Returns the Program that compiled the code executing in this frame (e.g. UserVariantBase::pgm), or the
    //! executing/caller Program for builtin frames, or nullptr if the code owner cannot be determined (callers fail
    //! closed on nullptr).
    DLLLOCAL virtual const QoreProgram* getCodeProgram() const = 0;

    //! Returns the frame whose code has the owner that getCodeProgram() returns
    /** This frame, or for a frame that has the owner of its caller's code the next outer one that names its own.  Every
        frame between the two has the same owner (see QoreFrameOwnerWalk)
    */
    DLLLOCAL virtual const QoreStackLocation* getCodeOwnerFrame() const {
        return this;
    }

    //! Returns true if the call has a frame on the thread's stack of local variables
    /** Asked for the entries of calls of user code only.  A fast path that makes a call without a frame pushes an entry
        of a type that returns false, so that get_local_vars() and set_local_var_value() can tell that the frame is
        missing and the call itself does nothing for it (qore#10307; see
        ProgramThreadCountContextHelper::getContextFrame())
    */
    DLLLOCAL virtual bool hasLocalVarFrame() const {
        return true;
    }
};

#ifdef DEBUG
DLLLOCAL void qore_dbg_call_stack_filter_hold_arm();
DLLLOCAL bool qore_dbg_call_stack_filter_wait_held(int64 timeout_ms = 10000);
DLLLOCAL void qore_dbg_call_stack_filter_release();
//! arms a one-shot hold of a scrub of an exception's host paths; see dbg_host_path_scrub_hold() (qore#9181)
DLLLOCAL void qore_dbg_host_path_scrub_hold_arm();
//! returns true if a thread is held within the time; false if the hold was released before, or after the time, which
//! disarms it
DLLLOCAL bool qore_dbg_host_path_scrub_wait_held(int64 timeout_ms);
//! releases the thread held, if any, and disarms the hold
DLLLOCAL void qore_dbg_host_path_scrub_release();
#endif

class QoreInternalCallStackLocationHelper : public QoreInternalStackLocation {
public:
    DLLLOCAL QoreInternalCallStackLocationHelper(const QoreProgramLocation& loc, const std::string& call,
        qore_call_t call_type) : loc(loc), call(call), call_type(call_type) {
    }

    DLLLOCAL virtual QoreProgram* getProgram() const override {
        return pgm;
    }

    DLLLOCAL const QoreProgram* getCodeProgram() const override {
        return pgm;
    }

    DLLLOCAL virtual const AbstractStatement* getStatement() const override {
        return stmt;
    }

    //! returns the source location of the element
    DLLLOCAL virtual const QoreProgramLocation& getLocation() const override {
        return loc;
    }

    //! returns the name of the function or method call
    DLLLOCAL virtual const std::string& getCallName() const override {
        return call;
    }

    DLLLOCAL virtual qore_call_t getCallType() const override {
        return call_type;
    }

protected:
    const QoreProgramLocation& loc;
    const std::string call;
    qore_call_t call_type;
    // written by stack_helper through its constructor's output references, so they take no initializers
    const AbstractStatement* stmt;
    QoreProgram* pgm;
    // last: pushes this location once it is fully constructed and pops it before any member is destroyed
    QoreProgramStackLocationHelper stack_helper{this, stmt, pgm};
};


//! Default expressions have no statement to install their source options (qore#10066).
/** Only change the language options that list operators and lvalue evaluation read from the thread.
    Keep the effective restrictions and call overrides, and restore the caller even on an exception.
*/
class DefaultExpressionOptions {
public:
    DLLLOCAL static bool differs(const QoreParseOptions* po) {
        return po && (runtime_get_parse_options() & mask()) != (*po & mask());
    }

    DLLLOCAL explicit DefaultExpressionOptions(const QoreParseOptions* po) {
        if (po) {
            const QoreParseOptions current = runtime_get_parse_options();
            const QoreParseOptions effective = (current & ~mask()) | (*po & mask());
            if (effective != current) {
                swap_runtime_parse_options(effective, stmt, loc, old);
                changed = true;
            }
        }
    }

    DLLLOCAL ~DefaultExpressionOptions() {
        if (changed) {
            update_runtime_statement_location(stmt, loc, old);
        }
    }

private:
    DLLLOCAL static QoreParseOptions mask() {
        return PO_STRICT_ARGS | PO_NEGATIVE_OFFSETS | QoreParseOptions::NO_STRING_INDEX_CHAR;
    }

    const AbstractStatement* stmt;
    const QoreProgramLocation* loc;
    QoreParseOptions old;
    bool changed = false;
};

class QoreProgramLocationHelper {
public:
    DLLLOCAL QoreProgramLocationHelper(ExceptionSink* xsink, const QoreProgramLocation* loc,
            const AbstractStatement* stat, const QoreParseOptions& parse_options) : has_po(true) {
        swap_runtime_statement_location(xsink, stat, loc, parse_options, statement, this->loc,
            this->parse_options);
    }

    DLLLOCAL QoreProgramLocationHelper(ExceptionSink* xsink, QoreParseOptions po) : has_po(true) {
        enter_compiled_body_options(xsink, po, statement, loc, parse_options);
    }

    DLLLOCAL QoreProgramLocationHelper(const QoreProgramLocation* loc) : has_po(false) {
        swap_runtime_location(loc, statement, this->loc);
    }

    DLLLOCAL ~QoreProgramLocationHelper() {
        if (has_po) {
            update_runtime_statement_location(statement, loc, parse_options);
        } else {
            update_runtime_statement_location(statement, loc);
        }
    }

protected:
    const QoreProgramLocation* loc;
    const AbstractStatement* statement;
    QoreParseOptions parse_options;
    bool has_po;
};

//! Restores the thread's runtime location and statement when it goes out of scope
/** For runtime code that runs Qore code in the frame of its caller, such as the on_exit and on_error handlers of a
    block, whose statements store their own locations: the caller's code continues in the location that it had, as
    the AST interpreter restores the location of each statement when it ends (AbstractStatement::exec()), which the
    IR interpreter and native code assume of the code that they call (see QoreIRInstruction::stmt_loc, qore#6646)
*/
class QoreRuntimeLocationRestoreHelper {
public:
    DLLLOCAL QoreRuntimeLocationRestoreHelper() : cache(get_runtime_location_cache()), loc(*cache.loc_ptr),
            statement(*cache.stmt_ptr) {
    }

    DLLLOCAL ~QoreRuntimeLocationRestoreHelper() {
        restore();
    }

    //! restores the location saved at construction now
    DLLLOCAL void restore() const {
        *cache.loc_ptr = loc;
        *cache.stmt_ptr = statement;
    }

    QoreRuntimeLocationRestoreHelper(const QoreRuntimeLocationRestoreHelper&) = delete;
    QoreRuntimeLocationRestoreHelper& operator=(const QoreRuntimeLocationRestoreHelper&) = delete;

private:
    RuntimeLocationCache cache;
    const QoreProgramLocation* loc;
    const AbstractStatement* statement;
};

class QoreProgramOptionalLocationHelper {
public:
    DLLLOCAL QoreProgramOptionalLocationHelper(const QoreProgramLocation* loc) : restore((bool)loc) {
        if (loc) {
            swap_runtime_location(loc, statement, this->loc);
        }
    }

    DLLLOCAL ~QoreProgramOptionalLocationHelper() {
        if (restore) {
            update_runtime_statement_location(statement, loc);
        }
    }

protected:
    const QoreProgramLocation* loc;
    const AbstractStatement* statement;
    bool restore;
};

// allows for the parse lock for the current program to be acquired by binary modules
class CurrentProgramRuntimeParseContextHelper {
public:
   // acquires the parse lock; if already acquired by another thread, then this call blocks until the lock can be acquired
   DLLEXPORT CurrentProgramRuntimeParseContextHelper();
   // releases the parse lock for the current program
   DLLEXPORT ~CurrentProgramRuntimeParseContextHelper();

private:
   // not implemented
   CurrentProgramRuntimeParseContextHelper(const CurrentProgramRuntimeParseContextHelper&) = delete;
   void* operator new(size_t) = delete;
};

// allows for implicit argument types to be set at parse time, for the code of an operator that sets the implicit
// arguments for it: the type of $1 and, for the code of foldl and foldr, which get the next element as $2, the type of
// $2; every other implicit argument has no parse-time type, and code that sets $1 alone unsets the type of $2 of an
// enclosing fold
class ParseImplicitArgTypeHelper {
public:
   //! \a sets_implicit_args is false for a block whose code runs with the implicit arguments of the enclosing code
   /** The types come from the operands that the operator has parse-initialized before: they depend on a narrowed type
       if the type of one of these operands does (see ParseNode::hasNarrowedType())
   */
   DLLLOCAL ParseImplicitArgTypeHelper(const QoreTypeInfo* ti, const QoreTypeInfo* ti2 = nullptr,
         bool sets_implicit_args = true)
         : ati(parse_set_implicit_arg_type_info(ti)), ati2(parse_set_implicit_arg2_type_info(ti2)),
           depth(parse_set_implicit_arg_ctx_depth(0)), old_narrowed(narrowed), old_inferred(inferred) {
      narrowed = ParseNarrowedTypeScope::isNarrowed();
      inferred = ParseNarrowedTypeScope::isInferred();
      parse_set_implicit_arg_ctx_depth(depth + (sets_implicit_args ? 1 : 0));
   }

   //! Returns true if the types of the implicit arguments of the code being parsed depend on a narrowed type
   DLLLOCAL static bool isNarrowed() {
      return narrowed;
   }

   //! Returns true if they depend on an inferred type (see ParseNode::hasInferredType())
   DLLLOCAL static bool isInferred() {
      return inferred;
   }

   DLLLOCAL ~ParseImplicitArgTypeHelper() {
      narrowed = old_narrowed;
      inferred = old_inferred;
      parse_set_implicit_arg2_type_info(ati2);
      parse_set_implicit_arg_type_info(ati);
      parse_set_implicit_arg_ctx_depth(depth);
   }

private:
   static thread_local constinit bool narrowed;
   static thread_local constinit bool inferred;

   const QoreTypeInfo* ati;
   const QoreTypeInfo* ati2;
   unsigned depth;
   bool old_narrowed;
   bool old_inferred;
};

// parse of the body of a function or a closure: the implicit arguments are those of its own call, so neither $1 nor
// $2 has the parse-time type of an enclosing operator's element, and a read of them that is not inside an operator
// that sets them is noted in \a reads (qore#5805)
class ParseFunctionBodyImplicitArgHelper {
public:
   DLLLOCAL ParseFunctionBodyImplicitArgHelper(bool& reads) : ati(parse_set_implicit_arg_type_info(nullptr)),
         ati2(parse_set_implicit_arg2_type_info(nullptr)), depth(parse_set_implicit_arg_ctx_depth(0)),
         old_reads(parse_set_function_reads_implicit_args(&reads)) {
      reads = false;
   }

   DLLLOCAL ~ParseFunctionBodyImplicitArgHelper() {
      parse_set_implicit_arg2_type_info(ati2);
      parse_set_implicit_arg_type_info(ati);
      parse_set_implicit_arg_ctx_depth(depth);
      parse_set_function_reads_implicit_args(old_reads);
   }

private:
   const QoreTypeInfo* ati;
   const QoreTypeInfo* ati2;
   unsigned depth;
   bool* old_reads;
};

// acquires a TID and thread entry, returns -1 if not successful
//! takes a TID for a new thread; \a creator is the code that starts it on its own behalf (qore#6750)
DLLLOCAL int get_thread_entry(bool reuse_last = false, QoreThreadCreator creator = QoreThreadCreator());
//! Returns true if the calling thread is not counted by exit() (no thread data, or the signal thread) and exit() has
//! closed the admission gate: the thread cannot register, and must not touch state that exit() ends
//! (qore#8294)
DLLLOCAL bool q_thread_refused_at_exit();

//! Starts a native thread of the library that runs no Qore code, with every signal blocked but those of its own faults
/** @return 0 or the error of pthread_create()
*/
DLLLOCAL int q_create_native_worker(pthread_t* id, void* (*entry)(void*), void* arg,
        const pthread_attr_t* attr = nullptr);
// acquires TID 0 and sets up the signal thread entry, always returns 0
DLLLOCAL int get_signal_thread_entry();
DLLLOCAL void deregister_signal_thread();
DLLLOCAL void register_thread(int tid, pthread_t ptid, QoreProgram* pgm, bool foreign = false,
    int flags = QTF_NONE);
DLLLOCAL void deregister_thread(int tid);
DLLLOCAL void delete_signal_thread();

// returns 1 if data structure is already on stack, 0 if not (=OK)
DLLLOCAL int thread_push_container(const AbstractQoreNode* n);
DLLLOCAL void thread_pop_container(const AbstractQoreNode* n);

class QoreFormatBoundsContext;

//! returns the format bounds context active in the current thread or nullptr if none is active
DLLLOCAL QoreFormatBoundsContext* thread_get_format_bounds();
//! sets the format bounds context for the current thread; nullptr means that value formatting is not bounded
DLLLOCAL void thread_set_format_bounds(QoreFormatBoundsContext* ctx);

// called when a StatementBlock has "on block exit" blocks
DLLLOCAL void pushBlock(block_list_t::iterator i);
// called when a StatementBlock has "on block exit" blocks
DLLLOCAL block_list_t::iterator popBlock();
// called by each "on_block_exit" statement to activate it's code for the block exit
DLLLOCAL void advance_on_block_exit();

//! returns the next entry of the current thread's local variable stack, for a variable that takes no value it owns
//! (self, LocalVar::instantiateSelf()), or nullptr if the stack cannot grow; it is then unchanged (qore#8470)
/** A variable that takes a value uses thread_instantiate_lvar(QoreValue, const LocalVar*), which releases the value
    if the stack cannot grow.  The debug hook of dbg_fail_local_var_instantiation() makes it fail as well

    @param local the variable that the entry is for, which the lookup cache of the stack records (#7936)
*/
DLLLOCAL LocalVarValue* thread_try_instantiate_lvar(const LocalVar* local) noexcept;
//! raises MEMORY-ALLOCATION-ERROR for a self variable that could not be instantiated (LocalVar::instantiateSelf(),
//! qore#8470) and returns -1
DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD int thread_fail_self_instantiation(ExceptionSink* xsink) noexcept;
//! returns the next entry of the current thread's local variable stack for a variable that takes \a nval
/** @throw std::bad_alloc if the stack cannot grow; it is then unchanged, and \a nval is released
    (thread_discard_unbound_value(), qore#8324)

    @param nval the value of the variable
    @param local the variable that the entry is for, which the lookup cache of the stack records (#7936)
*/
DLLLOCAL LocalVarValue* thread_instantiate_lvar(QoreValue nval, const LocalVar* local);
//! releases the value of a local variable whose instantiation failed, which the variable took (qore#8324)
/** A local variable takes its value also when its instantiation fails with std::bad_alloc (LocalVar::instantiate()):
    the value is released then, so that it is not lost while the exception propagates.  A destructor that this runs
    has no code to take its exceptions: they are reported as unhandled, as for qore_weak_share_copy()
*/
DLLLOCAL void thread_discard_unbound_value(QoreValue& nval) noexcept;
DLLLOCAL void thread_uninstantiate_lvar(ExceptionSink* xsink);
//! uninstantiates \a local; see ThreadLocalVariableData::uninstantiate(const LocalVar*, ExceptionSink*)
DLLLOCAL bool thread_uninstantiate_lvar(const LocalVar* local, ExceptionSink* xsink);
DLLLOCAL void thread_uninstantiate_self();

DLLLOCAL void thread_set_closure_parse_env(ClosureParseEnvironment* cenv);
DLLLOCAL ClosureParseEnvironment* thread_get_closure_parse_env();

DLLLOCAL ClosureVarValue* thread_instantiate_closure_var(const char* id, const QoreTypeInfo* typeInfo, QoreValue& nval,
    bool assign, bool read_only = false);
//! Creates a local's closure storage with the owning invocation's concrete constraint.
DLLLOCAL ClosureVarValue* thread_instantiate_closure_var(const LocalVar* local, const QoreTypeInfo* runtimeTypeInfo,
    QoreValue& nval, bool assign);
DLLLOCAL void thread_instantiate_closure_var(ClosureVarValue* cvar);
DLLLOCAL void thread_uninstantiate_closure_var(ExceptionSink* xsink);
//! uninstantiates the variable \a id; see ThreadClosureVariableStack::uninstantiate(const char*, ExceptionSink*)
DLLLOCAL void thread_uninstantiate_closure_var(const char* id, ExceptionSink* xsink);
DLLLOCAL ClosureVarValue* thread_find_closure_var(const char* id);
//! Returns true if the given ClosureVarValue is already present on the current thread's cvstack
/** Used by CVecInstantiator to avoid re-pushing CVVs that are already in scope, which would
    cause aliasing in name-based lookup (a caller-frame CVV shadowing a current-frame CVV with
    the same name). O(cvstack depth) per call.
*/
DLLLOCAL bool thread_closure_var_on_stack(const ClosureVarValue* cvv);
//! Like thread_find_closure_var() but returns nullptr instead of asserting when the variable is not found.
/** Used by the IR interpreter when a closure variable may or may not be on the cvstack
    (e.g., closures running on background threads where captured variables are in the
    ThreadSafeLocalVarRuntimeEnvironment, not on the cvstack).
*/
DLLLOCAL ClosureVarValue* thread_try_find_closure_var(const char* id);
DLLLOCAL ClosureVarValue* thread_try_find_closure_var_in_current_frame(const char* id);

DLLLOCAL ClosureVarValue* thread_get_runtime_closure_var(const LocalVar* id);
//! Safe version that returns nullptr when no runtime closure environment is set
DLLLOCAL ClosureVarValue* thread_try_get_runtime_closure_var(const LocalVar* id);
//! Resolve a closure variable using the current-frame versus captured-environment rules.
DLLLOCAL ClosureVarValue* thread_resolve_runtime_closure_var(const LocalVar* id);
DLLLOCAL const QoreClosureBase* thread_set_runtime_closure_env(const QoreClosureBase* current);
//! Returns true if a runtime closure environment is set on the current thread
DLLLOCAL bool thread_has_runtime_closure_env();

typedef std::vector<ClosureVarValue*> cvv_vec_t;
//! returns the closure-bound variables of \a vlist, each referenced, or nullptr if it has none
/** @throw std::bad_alloc nothing is then referenced (qore#8942)
*/
DLLLOCAL cvv_vec_t* thread_get_closure_vars_for_vlist(const LVarSet* vlist);
//! releases the references of the closure-bound variables of \a cv and deletes it (see ClosureVarVecHolder)
DLLLOCAL void thread_release_closure_vars(cvv_vec_t* cv);

//! holds the referenced closure-bound variables of a closure that is created until the closure takes them (qore#8942)
/** The closure's constructor leaves them to the caller if it fails (see QoreClosureBase)
*/
class ClosureVarVecHolder {
public:
    DLLLOCAL explicit ClosureVarVecHolder(cvv_vec_t* cv = nullptr) : cv(cv) {
    }

    DLLLOCAL ~ClosureVarVecHolder() {
        if (cv) {
            thread_release_closure_vars(cv);
        }
    }

    ClosureVarVecHolder(const ClosureVarVecHolder&) = delete;
    ClosureVarVecHolder& operator=(const ClosureVarVecHolder&) = delete;

    //! returns the variables held, which the holder keeps
    DLLLOCAL cvv_vec_t* operator*() const {
        return cv;
    }

    //! holds \a n; nothing must be held
    DLLLOCAL void reset(cvv_vec_t* n) {
        assert(!cv);
        cv = n;
    }

    //! returns the variables held, which the caller then owns
    DLLLOCAL cvv_vec_t* release() {
        cvv_vec_t* rv = cv;
        cv = nullptr;
        return rv;
    }

private:
    cvv_vec_t* cv;
};

DLLLOCAL void thread_push_frame_boundary();
DLLLOCAL void thread_pop_frame_boundary();
//! Pushes the frame boundaries of a call and takes the captured variables of the calling closure out of effect; returns
//! the closure for thread_leave_call_frame(); see ThreadCallFrameHelper
DLLLOCAL const QoreClosureBase* thread_enter_call_frame();
//! Pops the frame boundaries of a call and puts the captured variables of \a closure_env into effect again
DLLLOCAL void thread_leave_call_frame(const QoreClosureBase* closure_env);

//! Add a declaration whose value lives in a native frame to the result of get_local_vars().
DLLLOCAL void qore_add_unavailable_local(QoreHashNode& h, const LocalVar& lv, ExceptionSink* xsink);
//! Report a write that native code could not see from the runtime stack.
DLLLOCAL void qore_raise_native_local_set_error(const char* name, ExceptionSink* xsink);
DLLLOCAL QoreHashNode* thread_get_local_vars(int frame, ExceptionSink* xsink);
//! Returns the number of local variables on the current thread's runtime stack of the current Program, for tests
DLLLOCAL int64 thread_get_local_var_count(ExceptionSink* xsink);
//! Returns the number of closure-bound variables on the current thread's runtime stack of the current Program, for
//! tests
DLLLOCAL int64 thread_get_closure_var_count(ExceptionSink* xsink);
// returns 0 = OK, 1 = no such variable, -1 exception setting variable
DLLLOCAL int thread_set_local_var_value(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink);
// returns 0 = OK, 1 = no such variable, -1 exception setting variable
DLLLOCAL int thread_set_closure_var_value(int frame, const char* name, const QoreValue& val, ExceptionSink* xsink);

DLLLOCAL int get_implicit_element();
DLLLOCAL int save_implicit_element(int n_element);

DLLLOCAL VNode* update_get_vstack(VNode* vn);
DLLLOCAL void save_global_vnode(VNode* vn);
DLLLOCAL VNode* get_global_vnode();

class QoreContainerHelper {
    const AbstractQoreNode* n;
    bool err;

public:
    DLLLOCAL QoreContainerHelper(const AbstractQoreNode* n_n) {
        // FIXME! need to have an AbstactQoreNode::isContainer() function!
        qore_type_t t = n_n ? n_n->getType() : NT_NOTHING;
        if ((t == NT_LIST || t == NT_HASH || t == NT_OBJECT || t >= QORE_NUM_TYPES)) {
            if (!thread_push_container(n_n)) {
                n = n_n;
                err = false;
            }
            else {
                n = nullptr;
                err = true;
            }
        }
        else {
            n = nullptr;
            err = false;
        }
    }
    DLLLOCAL ~QoreContainerHelper() {
        if (n)
            thread_pop_container(n);
    }
    DLLLOCAL operator bool () const {
        return !err;
    }
};

DLLLOCAL const QoreListNode* thread_get_implicit_args();
DLLLOCAL void thread_set_implicit_args(QoreListNode* argv);

//! the number of empty implicit argument lists that a thread keeps for reuse (see thread_push_single_implicit_arg())
#define QORE_THREAD_SPARE_IMPLICIT_ARGV 4

//! Sets a list of a single value as the thread's implicit arguments, or none for NOTHING, and returns the old ones
/** The list is one of the thread's spare lists if it has one (see thread_pop_implicit_args()), so that the code of a
    map, select, map-select or streaming operator that reads its implicit arguments allocates no list for each element
    (qore#5694); the values that the code sees, and when the element is released, are those of
    SingleArgvContextHelper.

    @param val the value of the list, whose reference the list takes over
    @param canonical true to push the value as the IR interpreter pushes it (qore_list_private::pushCanonicalRaising()),
    false to push it as native code pushes it (qore_list_private::pushHeld(), which keeps its complex type)
    @param xsink for an exception that the push raises: a new list that cannot grow raises MEMORY-ALLOCATION-ERROR,
    releases the value and is set as the implicit arguments without it (qore#8468)

    @return the old implicit arguments, which the thread no longer holds: the caller restores them with
    thread_pop_implicit_args()
*/
DLLLOCAL const QoreListNode* thread_push_single_implicit_arg(QoreValue val, bool canonical, ExceptionSink* xsink);

//! Sets a list of two values as the thread's implicit arguments and returns the old ones
/** The list of a foldl or foldr expression: the accumulator and the element, as the AST interpreter's foldl and foldr
    set them for each element (ArgvContextHelper); the list is one of the thread's spare lists if it has one, as for
    thread_push_single_implicit_arg() (qore#5809); the list keeps its declared element type (auto), as the AST
    interpreter's argument list does (qore#7914), and a NOTHING value is an entry of the list

    @param val0 the first value (the accumulator), whose reference the list takes over
    @param val1 the second value (the element), whose reference the list takes over
    @param canonical true to push the values as the IR interpreter pushes them (pushCanonicalRaising()), false to push
    them as native code pushes them (pushHeld())
    @param xsink for an exception that a push raises

    @return the old implicit arguments, which the thread no longer holds: the caller restores them with
    thread_pop_implicit_args()
*/
DLLLOCAL const QoreListNode* thread_push_two_implicit_args(QoreValue val0, QoreValue val1, bool canonical,
        ExceptionSink* xsink);

//! Releases the thread's implicit arguments and restores \a old_argv
/** The implicit arguments are released as SingleArgvContextHelper releases them: their values are released here, in
    their order.  A list that the thread holds alone (no code kept a reference to <tt>$argv</tt>) is kept empty as a
    spare list for thread_push_single_implicit_arg() instead of being freed; a list that code kept stays that code's,
    with its values (qore#5694).
*/
DLLLOCAL void thread_pop_implicit_args(QoreListNode* old_argv, ExceptionSink* xsink);

//! the size in bytes of the slot of native code's frame that holds a QoreImplicitLoopContext (qore#7917)
#define QORE_IR_IMPLICIT_LOOP_CONTEXT_SIZE 24

//! The implicit-argument context of a loop that sets it once and changes only its element for each element (qore#7917)
/** A loop of map, select, map-select or a streaming operator whose body needs the implicit arguments begins the
    context once (thread_implicit_loop_begin()), sets each element (thread_implicit_loop_set()) and clears it
    (thread_implicit_loop_clear()), as the AST interpreter's SingleArgvContextHelper and ImplicitElementHelper of each
    element set and restore them, and ends the context at its exit (thread_implicit_loop_end()).  Between elements,
    the loop's list is either nullptr or empty and released (qore_list_private::releaseForReuse()), and the thread's
    implicit arguments and element are those of the code around the loop.
*/
struct QoreImplicitLoopContext {
    //! the implicit arguments of the thread before the loop (borrowed: their owner outlives the loop)
    QoreListNode* old_argv = nullptr;
    //! the implicit element of the thread before the loop
    int old_element = 0;
    //! the list of the loop, which holds the current element while it is set; nullptr if it has none
    QoreListNode* list = nullptr;
};

//! Returns an implicit-argument context of a loop for the IR interpreter: one of the thread's free contexts, or a new
//! one; native code keeps its contexts in its frame (qore#7917)
DLLLOCAL QoreImplicitLoopContext* thread_implicit_loop_alloc();

//! Gives back a context of thread_implicit_loop_alloc() whose loop ended (thread_implicit_loop_end())
DLLLOCAL void thread_implicit_loop_free(QoreImplicitLoopContext* ctx);

//! Begins the implicit-argument context of a loop; the thread's implicit arguments and element are unchanged
DLLLOCAL void thread_implicit_loop_begin(QoreImplicitLoopContext& ctx);

//! Sets an element of a loop: its index as the implicit element, then a list of \a val as the implicit arguments
/** \a val is taken over by the list; a value of NOTHING gives no list, so that $$ is NOTHING (qore#5804).
    @param canonical true to push the value as the IR interpreter pushes it (qore_list_private::pushCanonical()),
    false to keep its complex type (pushIntern(), as native code pushes it)
*/
DLLLOCAL void thread_implicit_loop_set(QoreImplicitLoopContext& ctx, QoreValue val, int64 element, bool canonical,
        ExceptionSink* xsink);

//! Clears the element of a loop, as thread_pop_implicit_args() and the restore of the implicit element release it
/** The implicit arguments of the code around the loop are restored first, then the value of the element is
    released (while the implicit element is still the element's index, as the AST interpreter releases it), and then
    the implicit element is restored.  The list is kept empty for the next element if the thread holds it alone;
    a list that code kept (a reference to $$) stays that code's with its value, and the next element takes another
    list (copy on write).
*/
DLLLOCAL void thread_implicit_loop_clear(QoreImplicitLoopContext& ctx, ExceptionSink* xsink);

//! Ends the implicit-argument context of a loop whose element is cleared: its empty list is kept as a spare list of
//! the thread or freed, which runs no code
DLLLOCAL void thread_implicit_loop_end(QoreImplicitLoopContext& ctx);

//! the largest storage (in entries) of the argument list of a call with many arguments that a thread keeps for reuse
/** A thread keeps one such list (thread_take_call_args()), whose storage takes up to 256 * sizeof(QoreValue) = 2 KB.
    A call of n arguments reuses it when its storage is more than n entries, which a call of n arguments grows a new list
    to (n + max(n / 4, LIST_PAD) entries): the list of a call of up to 205 arguments is kept, so a call of up to 205
    arguments allocates no argument list once one has run, and a call of more allocates its list unless an earlier
    call left a larger list (qore#8056).  A call that reuses the list is charged to the sandbox for all of its storage, which an
    idle list is not charged for (see qore_list_private::prepareReuse()).
*/
#define QORE_THREAD_CALL_ARGS_LARGE_MAX 256

//! Returns an empty list for the evaluated arguments of a call that the IR interpreter makes through the call's node
/** For a call of up to LIST_PAD arguments, the list is one of the thread's spare implicit argument lists if it has
    one (see thread_pop_implicit_args()); for a call of more, it is the thread's larger spare list of arguments if it
    has one; so that such a call allocates no argument list (qore#8056): the arguments of a call are the implicit
    arguments of the code that it calls.  The caller reserves storage for \a nargs values, and releases the list with
    thread_release_call_args() when the call has returned.

    @param nargs the number of arguments of the call
    @param xsink if given, a list that cannot be allocated raises MEMORY-ALLOCATION-ERROR here, and nullptr is returned;
    if not, it fails with std::bad_alloc
*/
DLLLOCAL QoreListNode* thread_take_call_args(size_t nargs, ExceptionSink* xsink = nullptr);

//! thread_take_call_args() for a call of 1 to LIST_PAD arguments, whose code knows that it has so many (the JIT's
//! direct calls, qore#8056): one of the thread's spare implicit argument lists, or a new list of that storage
DLLLOCAL QoreListNode* thread_take_call_args_small(ExceptionSink* xsink = nullptr);

//! Releases the argument list of a call taken with thread_take_call_args() when the call has returned
/** The values are released in their order, as the release of the list releases them.  A list that the thread holds
    alone (the code that was called kept no reference to <tt>$argv</tt>) is kept empty as a spare list instead of being
    freed: as one of the spare implicit argument lists if it has the storage of LIST_PAD + 1 values, or as the larger
    spare list of arguments if it has storage for up to QORE_THREAD_CALL_ARGS_LARGE_MAX; a list that code kept stays
    that code's, with its values, and a larger list is freed (qore#8056).
*/
DLLLOCAL void thread_release_call_args(QoreListNode* args, ExceptionSink* xsink);

//! Holds an argument list of a call and releases it with thread_release_call_args() when it goes out of scope, also
//! when a C++ exception unwinds the call (qore#8056)
class QoreCallArgsHolder {
public:
    //! takes over the reference of \a args, which can be nullptr
    DLLLOCAL QoreCallArgsHolder(QoreListNode* args, ExceptionSink* xsink) : args(args), xsink(xsink) {
    }

    DLLLOCAL ~QoreCallArgsHolder() {
        if (args) {
            thread_release_call_args(args, xsink);
        }
    }

    QoreCallArgsHolder(const QoreCallArgsHolder&) = delete;
    QoreCallArgsHolder& operator=(const QoreCallArgsHolder&) = delete;

    //! returns the list
    DLLLOCAL QoreListNode* operator*() const {
        return args;
    }

    //! returns the list
    DLLLOCAL QoreListNode* operator->() const {
        return args;
    }

    //! returns true if a list is held
    DLLLOCAL explicit operator bool() const {
        return args != nullptr;
    }

    //! gives up the list, whose reference the caller takes over
    DLLLOCAL QoreListNode* release() {
        QoreListNode* rv = args;
        args = nullptr;
        return rv;
    }

private:
    QoreListNode* args;
    ExceptionSink* xsink;
};

DLLLOCAL LocalVarValue* thread_find_lvar(const char* id);
DLLLOCAL LocalVarValue* thread_try_find_lvar(const char* id);
DLLLOCAL LocalVarValue* thread_find_lvar(const LocalVar* local);
DLLLOCAL LocalVarValue* thread_try_find_lvar(const LocalVar* local);

// to get the current runtime object
DLLLOCAL QoreObject* runtime_get_stack_object();
// to get the current runtime class
DLLLOCAL const qore_class_private* runtime_get_class();
//! returns the current runtime class of the thread, or nullptr, also on a thread without thread data (a native thread)
DLLLOCAL const qore_class_private* runtime_get_class_if_any();
//! returns the class context of the code that made the call running now, or nullptr if it ran in no class
/** Set for every call that a code context helper (CodeContextHelperBase) runs: in a builtin method, it is the class
    context of the code that called the method
*/
DLLLOCAL const qore_class_private* runtime_get_caller_class();
//! returns the object context of the code that made the call running now, or nullptr if it ran outside an object
/** Set for every call that a code context helper (CodeContextHelperBase) runs: in a builtin method, it is the
    receiver object of the method that called the builtin (qore#8630)
*/
DLLLOCAL QoreObject* runtime_get_caller_object();
//! Records the caller's object and Program for reflection construction ownership (qore#8630)
DLLLOCAL void qore_set_reflection_creator_context(const QoreObject* reflection_self, const QoreObject* creator_obj,
        const QoreProgram* creator_pgm, const QoreObject*& old_reflection_self, const QoreObject*& old_creator_obj,
        const QoreProgram*& old_creator_pgm);
//! Restores the previous reflection construction ownership context (qore#8630)
DLLLOCAL void qore_restore_reflection_creator_context(const QoreObject* old_reflection_self,
        const QoreObject* old_creator_obj, const QoreProgram* old_creator_pgm);
//! Resolves the creator Program and receiver object if constructing through reflection (qore#8630)
DLLLOCAL void qore_resolve_reflection_creator(const QoreProgram*& pgm, const QoreObject*& self);
DLLLOCAL void runtime_get_object_and_class(QoreObject*& obj, const qore_class_private*& qc);
//! returns the current Program and class context with one thread-local lookup
DLLLOCAL void runtime_get_program_and_class(QoreProgram*& pgm, const qore_class_private*& qc);
// to get or set the current generic receiver type for static generic method bodies
DLLLOCAL const QoreTypeInfo* runtime_get_receiver_type_info();
DLLLOCAL const QoreTypeInfo* runtime_set_receiver_type_info(const QoreTypeInfo* ti);
DLLLOCAL const QoreTypeInfo* runtime_set_receiver_type_info(void* thread_data_ptr, const QoreTypeInfo* ti);
class MethodVariantBase;
class UserVariantBase;
//! Consolidated enter/leave for owning native AOT method calls (qore_rt_try_enter_native_method_v1 / leave)
DLLLOCAL int qore_native_method_context_enter(void* storage, QoreProgram* ctx_pgm, const QoreMethod* qmethod,
        const QoreClass* target_qc, const MethodVariantBase* method, const UserVariantBase* uvb,
        const QoreTypeInfo* receiver_ti, bool is_self_method, QoreObject* explicit_obj, ExceptionSink* xsink);
//! enters the context of an owning native method call whose checks the caller made (the JIT fast entries,
//! qore#8154 and qore#8168); left with qore_native_method_context_leave()
DLLLOCAL void qore_native_method_context_enter_checked(void* storage, QoreObject* obj, const MethodVariantBase* method,
        const UserVariantBase* uvb, QoreProgram* pgm, const QoreTypeInfo* receiver_ti, ExceptionSink* xsink);
DLLLOCAL void qore_native_method_context_leave(void* storage);
// for methods that behave differently when called within the method itself (methodGate(), memberGate(), etc)
DLLLOCAL bool runtime_in_object_method(const char* name, const QoreObject* o);

//! The source Program of a class that CodeContextHelperBase takes for its frame
struct QoreClassSourceProgramInfo {
    //! the source Program (see qore_class_private::getSourceProgramForCall()), or nullptr if the class has none
    QoreProgram* pgm = nullptr;
    //! true if a reference was taken to \a pgm: it is neither the current Program nor one with module lifetime, nor
    //! one that the thread deletes
    bool referenced = false;
};

class CodeContextHelperBase {
private:
    const char* old_code;
    QoreObject* old_obj;
    const qore_class_private* old_class;
    const qore_class_private* old_caller_class;
    QoreObject* old_caller_obj;
    //! the closure whose captured variables were in effect when the frame was entered; see init()
    const QoreClosureBase* old_closure_env;
    QoreProgram* old_call_program_context;
    QoreObject* old_rc_obj;
    const qore_class_private* old_rc_class;
    //! the source Program of the class, if a reference to it had to be taken; released by the destructor
    /** The Program is the call context of the frame (call_program_context), which code run in the frame uses; it is
        kept while the frame runs, as the Program can be deleted in another thread (see
        qore_class_private::getSourceProgramForCall())
    */
    QoreProgram* referenced_class_pgm = nullptr;
    bool do_ref,
        do_program_context,
        do_rc_update;

    ExceptionSink* xsink;

public:
    DLLLOCAL CodeContextHelperBase(const char* code, QoreObject* obj, const qore_class_private* c,
            ExceptionSink* xsink, bool ref_obj = true);

    //! as above; also returns the source Program of the class that the helper takes for its frame
    DLLLOCAL CodeContextHelperBase(const char* code, QoreObject* obj, const qore_class_private* c,
            ExceptionSink* xsink, bool ref_obj, QoreClassSourceProgramInfo& spgm_info);

    //! as the first constructor; \a user_code is true for the body of user code (CT_USER)
    /** The body of user code that has neither a class nor an object (a plain function, a closure created outside a
        class) runs with the call Program context of the Program that it runs in, as a method runs with that of its
        class (qore#7394); builtin code keeps the call Program context of its caller, which is the code that called it
    */
    DLLLOCAL CodeContextHelperBase(const char* code, QoreObject* obj, const qore_class_private* c,
            ExceptionSink* xsink, bool ref_obj, bool user_code);

    DLLLOCAL ~CodeContextHelperBase();

private:
    DLLLOCAL void init(const char* code, QoreObject* obj, const qore_class_private* c, bool ref_obj,
            QoreClassSourceProgramInfo* spgm_info, bool user_code = false);
};

//! Runs the body of a plain function or a static method in its own object and class context
/** A call of user code runs a plain function's body without an object or a class, and a static method's body
    without an object in the class of its variant (UserVariantBase::eval()); the paths that run the body without that
    call (the runtime fast-call helpers, the IR interpreter's inline calls and native code calling a fast entry
    directly) switch to that context with this helper, as ObjectSubstitutionHelper does, and restore the caller's
    when it is destroyed.  It does nothing when the thread already has that context, as for a plain function called
    from a plain function or from top-level code, and it updates the thread's RuntimeConfig through its data (as
    sync_runtime_config_program() does), so a switch makes no thread-local lookup when the caller gives the thread's
    data, and the runtime helpers set the call's implicit arguments with it (as ArgvContextHelper does) in the same
    lookup.
*/
//! The tag of the constructor of ObjectSubstitutionHelper that also sets the call Program
//! context of the frame of a method or a closure that runs without CodeContextHelperBase (qore#7079)
/** The paths that run the body of a method or a closure without UserVariantBase::eval() (the runtime fast-call
    helpers, the IR interpreter's inline calls) set its object and class context with ObjectSubstitutionHelper or
    CalleeContextHelper; with this tag, ObjectSubstitutionHelper (and CalleeProgramContextHelper, which extends
    CalleeContextHelper) also sets its call Program context (call_program_context) as
    CodeContextHelperBase does: the source Program of the class, or else the Program of the object.  The calls made in
    the body take it as the Program of their caller (qore_get_call_program_context()): their frames record it, which
    the code that reads the Programs of the frames (Program::getCallerCapabilityMask(), for example) sees, and a call
    into a module's Program takes it as its caller (CodeEvaluationHelper).

    The helper is created once the thread has entered the Program the code runs in (ProgramThreadCountContextHelper):
    in the usual case, a class whose source Program is that Program, no reference is taken to it, and nothing is
    written when the thread has that context already.  The helper uses the thread data that it has already and reads
    the current Program from it, so that the fast call paths make no other call for this (qore#7079: the separate
    helper that did it cost about 140 instructions per call).  The context is restored, and a reference taken to the
    class's Program released, when the helper is destroyed, before its object and class context are restored.
*/
struct QoreSetCallProgramContext {};

class CalleeContextHelper {
public:
    //! Switches to the callee's context if the thread does not have it
    /** @param thread_data_ptr the current thread's data (get_thread_data_for_native_calls())
        @param cls the class of a static method, or nullptr for a plain function
    */
    DLLLOCAL CalleeContextHelper(void* thread_data_ptr, const qore_class_private* cls = nullptr);

    //! Switches to the context of code of a class with an object if the thread does not have it
    /** @param thread_data_ptr the current thread's data (get_thread_data_for_native_calls())
        @param obj the object of the code (the object of a call of a normal method), or nullptr for none
        @param cls the class of the code, or nullptr for none (a plain function)

        Used for the default values of a call (qore#7066), whose code is evaluated in the context of the code that
        declared them
    */
    DLLLOCAL CalleeContextHelper(void* thread_data_ptr, QoreObject* obj, const qore_class_private* cls);

    //! Sets the implicit arguments of the call, as ArgvContextHelper does, and switches to the callee's context if
    //! the thread does not have it
    /** @param argv the implicit arguments, which the helper dereferences when it is destroyed
        @param xsink for exceptions raised when the arguments are dereferenced
        @param cls the class of a static method, or nullptr for a plain function
    */
    DLLLOCAL CalleeContextHelper(QoreListNode* argv, ExceptionSink* xsink, const qore_class_private* cls = nullptr);

    //! Restores the context that the constructor replaced, if any, and the implicit arguments, if it set them
    DLLLOCAL ~CalleeContextHelper() {
        if (argv_set) {
            restoreArgv();
        }
        if (switched) {
            restoreContext();
        }
    }

    CalleeContextHelper(const CalleeContextHelper&) = delete;
    CalleeContextHelper& operator=(const CalleeContextHelper&) = delete;

    //! returns the current thread's data, which the helper got when it was created (for
    //! QoreFunctionCallProgramContextHelper)
    DLLLOCAL void* getThreadData() const {
        return td;
    }

    //! releases the implicit arguments that the helper set before it is destroyed, in the frame of the call, as the
    //! AST interpreter releases them (issue #5882); the destructor restores the caller's
    DLLLOCAL void releaseArgv();

protected:
    //! the current thread
    ThreadData* td;
    //! the sink for the dereference of the call's implicit arguments, if it set them (\a argv_set), and for
    //! CalleeProgramContextHelper's release of the class's source Program; one member for both, which are the same
    //! sink, so that the helpers, locals of the frames of calls, are no larger than they must be
    ExceptionSink* xsink = nullptr;

private:
    QoreObject* old_obj;
    const qore_class_private* old_class;
    QoreObject* old_rc_obj;
    const qore_class_private* old_rc_class;
    //! the implicit arguments that the call's replaced, if it set them
    QoreListNode* old_argv = nullptr;
    // the flags last: CalleeProgramContextHelper's own flags are placed in the padding after them (the helpers are
    // locals of the frames of calls, and of each level of a recursion, see CalleeProgramContextHelper)
    //! true if the constructor switched the context
    bool switched = false;
    //! true if the constructor set the call's implicit arguments
    bool argv_set = false;

    DLLLOCAL void switchContext(const qore_class_private* cls);
    DLLLOCAL void switchObjectContext(QoreObject* obj, const qore_class_private* cls);
    DLLLOCAL void restoreContext();
    DLLLOCAL void restoreArgv();
};

//! Switches to the context of a static method or of a closure without an object, as CalleeContextHelper does, and
//! sets the call Program context of its frame (see QoreSetCallProgramContext)
/** A class of its own, so that the calls of plain functions, which use CalleeContextHelper, do not pay for it
    (qore#7079)
*/
class CalleeProgramContextHelper : public CalleeContextHelper {
public:
    //! Switches to the context of code of the class \a cls and sets the call Program context of its frame
    /** @param thread_data_ptr the current thread's data (get_thread_data_for_native_calls())
        @param cls the class of the static method or of the closure, or nullptr if it has none
        @param xsink for an exception raised when a reference to the class's source Program is released
    */
    DLLLOCAL CalleeProgramContextHelper(void* thread_data_ptr, const qore_class_private* cls, ExceptionSink* xsink);

    //! Sets the implicit arguments of the call, switches to the context of a static method of \a cls and sets the
    //! call Program context of its frame
    DLLLOCAL CalleeProgramContextHelper(QoreListNode* argv, ExceptionSink* xsink, const qore_class_private* cls);

    //! Restores the call Program context, before the base class restores the rest
    DLLLOCAL ~CalleeProgramContextHelper() {
        if (call_pgm_restore) {
            restoreCallProgramContext();
        }
    }

private:
    // the flags first: they take the padding at the end of CalleeContextHelper (whose last members are flags), and
    // the sink is CalleeContextHelper's, so that the helper, a local of the frame of each inline call of a static
    // method or closure in the IR interpreter and so of each level of a recursion, adds only the two Programs to it
    // (examples/test/qore/stack/recursion-frame-budget.qtest)
    //! true if the constructor changed the call Program context
    bool call_pgm_switched = false;
    //! true if the destructor has to restore the call Program context or release \a referenced_class_pgm
    bool call_pgm_restore = false;
    //! the caller's call Program context, restored if \a call_pgm_switched
    QoreProgram* old_call_pgm = nullptr;
    //! the source Program of the class if a reference to it was taken; released after the context is restored (with
    //! CalleeContextHelper::xsink)
    QoreProgram* referenced_class_pgm = nullptr;

    //! restores the call Program context and releases the reference to the class's source Program, if any
    DLLLOCAL void restoreCallProgramContext();
};

class ObjectSubstitutionHelper {
private:
   //! the current thread
   ThreadData* td;
   QoreObject* old_obj;
   const qore_class_private* old_class;
   QoreObject* old_rc_obj;
   const qore_class_private* old_rc_class;
   //! the caller's call Program context, restored if \a call_pgm_switched (QoreSetCallProgramContext)
   QoreProgram* old_call_pgm = nullptr;
   //! the source Program of the class if a reference to it was taken; released after the context is restored
   QoreProgram* referenced_class_pgm = nullptr;
   //! the sink for the release of \a referenced_class_pgm
   ExceptionSink* call_pgm_xsink = nullptr;
   //! true if the constructor changed the call Program context
   bool call_pgm_switched = false;

public:
   DLLLOCAL ObjectSubstitutionHelper(QoreObject* obj, const qore_class_private* c);

   //! As the constructor above, but keeps the current class context if \a keep_class is true (\a c is then ignored)
   /** For a static method call that gives no class context (a variant resolved at run time), which keeps the caller's,
       without a second lookup of the thread data (qore#7146)
   */
   DLLLOCAL ObjectSubstitutionHelper(QoreObject* obj, const qore_class_private* c, bool keep_class);

   //! Substitutes the object and class context of a method of \a c run with \a obj and sets the call Program context
   //! of its frame (see QoreSetCallProgramContext)
   /** @param xsink for an exception raised when a reference to the class's source Program is released
   */
   DLLLOCAL ObjectSubstitutionHelper(QoreObject* obj, const qore_class_private* c, QoreSetCallProgramContext,
         ExceptionSink* xsink);

   //! As above, reusing an already-fetched ThreadData pointer on the current thread
   DLLLOCAL ObjectSubstitutionHelper(ThreadData* td, QoreObject* obj, const qore_class_private* c,
         QoreSetCallProgramContext, ExceptionSink* xsink);

   DLLLOCAL ~ObjectSubstitutionHelper();
};

class OptionalClassObjSubstitutionHelper {
public:
    DLLLOCAL OptionalClassObjSubstitutionHelper(const qore_class_private* qc);
    DLLLOCAL ~OptionalClassObjSubstitutionHelper();

private:
    QoreObject* old_obj;
    const qore_class_private* old_class;
    QoreObject* old_rc_obj;
    const qore_class_private* old_rc_class;
    bool subst;
};

class ClassOnlySubstitutionHelper {
public:
    DLLLOCAL ClassOnlySubstitutionHelper(const qore_class_private* qc);
    DLLLOCAL ~ClassOnlySubstitutionHelper();

private:
    const qore_class_private* old_class;
    const qore_class_private* old_rc_class;
    bool do_rc_update;
};

class OptionalClassOnlySubstitutionHelper {
public:
    DLLLOCAL OptionalClassOnlySubstitutionHelper(const qore_class_private* qc);
    DLLLOCAL ~OptionalClassOnlySubstitutionHelper();

private:
    const qore_class_private* old_class;
    const qore_class_private* old_rc_class;
    bool subst;
};

class ThreadSafeLocalVarRuntimeEnvironmentHelper {
private:
   const QoreClosureBase* prev;

public:
   DLLLOCAL ThreadSafeLocalVarRuntimeEnvironmentHelper(const QoreClosureBase* current);
   DLLLOCAL ~ThreadSafeLocalVarRuntimeEnvironmentHelper();
};

typedef std::map<const LocalVar*, ClosureVarValue*, LocalVarDeclarationOrder> cvar_map_t;
typedef std::set<ClosureVarValue*> cvv_set_t;

class ThreadSafeLocalVarRuntimeEnvironment {
private:
    cvar_map_t cmap;
    cvv_set_t cvvset;

public:
    DLLLOCAL ThreadSafeLocalVarRuntimeEnvironment(const lvar_set_t* vlist);
    DLLLOCAL ~ThreadSafeLocalVarRuntimeEnvironment();
    DLLLOCAL ClosureVarValue* find(const LocalVar* id) const;
    DLLLOCAL bool hasVar(ClosureVarValue* cvv) const;
    DLLLOCAL void del(ExceptionSink* xsink);

    DLLLOCAL bool empty() {
        return cmap.empty();
    }

    DLLLOCAL const cvar_map_t& getMap() const {
        return cmap;
    }
};

struct ThreadLocalProgramData;
class QoreThreadEntryHandlers;

//! A thread's entry into a Program, for the Program's thread entry and exit handlers
/** See Program::setThreadEntryHandler() and design/program-thread-entry-handlers.md.

    Every point where a thread starts running the code of a Program enters a frame: a ProgramThreadCountContextHelper
    that switches to the Program (or that finds the Program current but not entered), a background thread for its
    whole life, and a parse commit started from another Program.  The thread's entered Program is set for the life of
    the frame.  If the Program differs from the thread's entered Program before, has handlers, and no handler is
    running on the thread, the entry handler runs when the frame is entered and the exit handler runs, with the value
    returned by the entry handler, when the frame is exited.

    The frame holds a reference to the handlers that it ran, so that the exit handler that runs is the one paired with
    the entry handler that ran, even if the handlers of the Program are replaced or cleared in the meantime.
*/
class ThreadEntryHandlerFrame {
public:
    DLLLOCAL ThreadEntryHandlerFrame() = default;

    //! exits the frame if it is still entered; exceptions raised by the exit handler then are handled here
    DLLLOCAL ~ThreadEntryHandlerFrame() {
        if (active) {
            exit(nullptr);
        }
    }

    DLLLOCAL ThreadEntryHandlerFrame(const ThreadEntryHandlerFrame&) = delete;
    DLLLOCAL ThreadEntryHandlerFrame& operator=(const ThreadEntryHandlerFrame&) = delete;

    //! enters the frame for the given Program, running its entry handler if there is one to run
    /** @param pgm the Program the thread enters; the caller guarantees that it stays valid while the frame is entered
        @param xsink receives the exceptions of the entry handler; if null, they are handled here

        @return 0 if the frame is entered, -1 if the entry handler raised an exception, in which case the frame is not
        entered, the thread's entered Program is unchanged, and the caller must not run the Program's code
    */
    DLLLOCAL int enter(QoreProgram* pgm, ExceptionSink* xsink);

    //! enters the frame for the given Program on the given thread, which is the current thread
    DLLLOCAL int enter(ThreadData* td, QoreProgram* pgm, ExceptionSink* xsink);

    //! exits the frame, running the exit handler paired with the entry handler that ran, if any
    /** The exit handler runs while the thread's entered Program is still the frame's Program; it is restored
        afterwards.  The exit handler runs even when an exception is pending, as when the frame is exited while the
        stack unwinds.

        @param xsink receives the exceptions of the exit handler, after any exception already there; if null, they are
        handled here
    */
    DLLLOCAL void exit(ExceptionSink* xsink);

    //! exits the frame on the given thread, which is the current thread; see exit(ExceptionSink*)
    DLLLOCAL void exit(ThreadData* td, ExceptionSink* xsink);

    //! exits the frame on the given thread without running the exit handler, which cannot be run (qore#9709)
    DLLLOCAL void abandon(ThreadData* td, ExceptionSink* xsink) noexcept;

    //! returns true if the frame is entered
    DLLLOCAL bool isActive() const {
        return active;
    }

    //! returns true if the frame is entered for a Program with an exit handler and no entry handler
    DLLLOCAL bool hasExitHandlerOnly() const;

    //! returns true if the last entry failed with a C++ exception during or after the entry handler
    DLLLOCAL bool handlerFailedWithCppException() const {
        return handler_cpp_exception;
    }

private:
    //! runs the entry handler of the Program, if any; see enter()
    DLLLOCAL QORE_INTERN_NOINLINE int enterHandlers(ThreadData* td, QoreProgram* pgm, ExceptionSink* xsink);
    //! runs the exit handler paired with the entry handler that ran; see exit(); never throws: a C++ exception is
    //! recorded in the sink
    DLLLOCAL QORE_INTERN_NOINLINE void exitHandlers(ThreadData* td, ExceptionSink* xsink);
    //! leaves the frame for an entry whose handler failed: no exit handler runs for it; never throws
    DLLLOCAL void failEntry(ThreadData* td, ExceptionSink& handler_xsink) noexcept;

    //! the thread's entered Program before the frame
    QoreProgram* old_entry_pgm = nullptr;
    //! the handlers whose entry handler ran, or nullptr; a reference is held while the frame is entered
    QoreThreadEntryHandlers* handlers = nullptr;
    //! the value returned by the entry handler, passed to the exit handler
    QoreValue token;
    //! true while the frame is entered
    bool active = false;
    //! true if the last entry failed with a C++ exception during or after the entry handler (issue #6255)
    bool handler_cpp_exception = false;
};

#ifdef DEBUG
//! the ID of the Program whose code runs, as cancellation scopes see it (for dbg_caller_decisions())
DLLLOCAL qore_program_id_t qore_dbg_cancel_scope_code_program_id();
//! true if the thread is in a method of an object with lent state (for dbg_caller_decisions())
DLLLOCAL bool qore_dbg_in_lent_state_method();
//! true if work that the calling code hands on keeps restrictions of the code that an object was lent to
DLLLOCAL bool qore_dbg_work_has_lent_to_restrictions();
//! true if work that the calling code hands on runs for code that does not hold the DEBUGGER domain
DLLLOCAL bool qore_dbg_work_lacks_debugger();
#endif

//! returns true if a call into the given Program must enter it although it is the thread's current Program
/** This is the case when the Program has thread entry handlers and is not the thread's entered Program: the current
    Program can be set without entering it, for example while a Program is parsed or committed, or while metadata
    of a Program is looked up.  Callers that skip ProgramThreadCountContextHelper for a call within the current
    Program must check this first; ProgramThreadCountContextHelper::set() checks it itself.  Binary modules use the
    exported qore_program_thread_entry_pending().
*/
DLLLOCAL bool thread_entry_pending(const QoreProgram* pgm);

//! returns true if \a pgm is the current Program of the thread with the data \a td, which has entered it (qore#9709)
/** Both are compared: code of another Program can run without an entry of that Program, as the current Program can be
    set alone (see thread_entry_pending()).  A comparison of the entered Program only would leave out an entry of \a pgm
    there; the called code sets its Program itself, so nothing but the number of entries would show it.

    For code outside thread.cpp, where ThreadData is not a complete type if each source file is compiled separately
*/
DLLLOCAL bool qore_thread_entered_program(const ThreadData* td, const QoreProgram* pgm);

//! A thread that runs Qore code since an epoch of type retirement (see qore_type_retire_epoch)
struct QoreTypeRetirementThread {
    //! the thread's TID
    int tid;
    //! the epoch that the thread published when it entered Qore code
    uint64_t epoch;
};

//! Scans the threads for the type retirement epochs that they published (see qore_type_retire_epoch)
/** @param below if not 0, \a threads receives each thread whose epoch is not 0 and is less than this value: the
    threads that an item retired at this epoch waits for
    @param threads if not null, receives the threads found, in the order of their TIDs

    @return the lowest epoch of the threads that run Qore code, or 0 if none does
*/
//! Result of a type-retirement epoch scan: the minimum active epoch and a witness that held it (qore#9410)
struct QoreTypeRetirementMin {
    //! minimum active epoch across explicit holds and threads, or 0 if none is active
    uint64_t epoch = 0;
    //! witness that held \a epoch: -1 for an explicit QoreTypeEpochHold, >= 0 for a TID, -2 for none
    int witness_tid = -2;
};

DLLLOCAL uint64_t qore_type_retirement_scan(uint64_t below, std::vector<QoreTypeRetirementThread>* threads);

//! Scans explicit holds and active threads for the minimum active type epoch and records a witness (qore#9410)
DLLLOCAL QoreTypeRetirementMin qore_type_retirement_scan_min();

//! Returns true if \a witness still holds an active type epoch <= \a witness.epoch (O(1) fast check; qore#9410)
/** Handles explicit holds (witness_tid == -1), thread exit (thread_data == nullptr), and TID reuse
    (a reused TID with a newer epoch > witness.epoch returns false; one with 0 < epoch <= witness.epoch still blocks).
*/
DLLLOCAL bool qore_type_retirement_witness_holds(const QoreTypeRetirementMin& witness);

#ifdef DEBUG
//! Returns the total number of full thread scans performed by qore_type_retirement_scan*() (qore#9410)
DLLLOCAL int64_t qore_dbg_type_retirement_full_scans();
#endif

//! Publishes the current epoch of type retirement in a thread's slot (see qore_type_retire_epoch; issue #6419)
/** The epoch is read again after it is published: a scan that read the slot before the store is ordered before the
    second load in the total order of sequentially consistent operations, so that load reads the epoch of the
    retirement that the scan was made for (or a later one) and synchronizes with its orphaning stores; the thread then
    reads only tombstones where that retirement orphaned a pointer.  The slot holds the higher epoch afterwards.
*/
static inline void qore_publish_type_epoch(std::atomic<uint64_t>& slot) {
    uint64_t e = qore_type_retire_epoch.load(std::memory_order_seq_cst);
    slot.store(e, std::memory_order_seq_cst);
    uint64_t e2 = qore_type_retire_epoch.load(std::memory_order_seq_cst);
    if (e2 != e) {
        slot.store(e2, std::memory_order_seq_cst);
    }
}

//! Publishes the thread's epoch of type retirement while it reads types outside Qore code (issue #6419)
/** For library code that reads derived types without a Program context (the orphaning of retired derived types, for
    example); nothing is done in a thread that runs Qore code or has no thread data
*/
class QoreTypeEpochEntryHelper {
public:
    //! Publishes the epoch if @a enter is true
    /** The condition is an argument, and not a reason to hold the object in a std::optional: the slot has a value in
        any case.  Clang on aarch64 reads the slot of an empty std::optional together with its flag, without a branch,
        which valgrind reports although the value does not matter
    */
    DLLLOCAL explicit QoreTypeEpochEntryHelper(bool enter = true);
    DLLLOCAL ~QoreTypeEpochEntryHelper();

    DLLLOCAL QoreTypeEpochEntryHelper(const QoreTypeEpochEntryHelper&) = delete;
    DLLLOCAL QoreTypeEpochEntryHelper& operator=(const QoreTypeEpochEntryHelper&) = delete;

    //! Clears the epoch if this object published it; the destructor does nothing afterwards
    DLLLOCAL void leave();

private:
    std::atomic<uint64_t>* slot = nullptr;
};

//! Makes the thread quiescent while it waits in a builtin's blocking wait made for the program (issue #6419)
/** The thread's epoch is cleared before the wait and published again after it, unless the thread runs a frame that
    holds a type read through a derived type (qore_type_unsafe_frame_add()); afterwards, the retired declarations that are
    pending are freed if they can be.  Only for waits that no type check spans: see "Quiescent waits" in
    design/derived-type-retirement.md for the list and the review of each.
*/
class QoreTypeQuiescentWaitHelper {
public:
    DLLLOCAL QoreTypeQuiescentWaitHelper() noexcept;
    DLLLOCAL ~QoreTypeQuiescentWaitHelper();

    DLLLOCAL QoreTypeQuiescentWaitHelper(const QoreTypeQuiescentWaitHelper&) = delete;
    DLLLOCAL QoreTypeQuiescentWaitHelper& operator=(const QoreTypeQuiescentWaitHelper&) = delete;

private:
    //! the state that qore_quiescent_wait_enter() returned
    void* state;
};

//! Enters a quiescent wait: the one implementation of QoreTypeQuiescentWaitHelper and of the public
//! QoreQuiescentWaitHelper (qore#8758)
/** Counts the wait in the thread's ThreadData::quiescent_wait_depth and clears its epoch unless it runs a frame that
    holds a type read through a derived type or is quiescent already

    @return the state that qore_quiescent_wait_leave() takes, or nullptr in a thread that %Qore does not know
*/
DLLLOCAL void* qore_quiescent_wait_enter() noexcept;

//! Leaves a quiescent wait entered with qore_quiescent_wait_enter(), in the same thread
/** Publishes the epoch again if the wait cleared it, then frees the retired declarations that can be freed
*/
DLLLOCAL void qore_quiescent_wait_leave(void* state) noexcept;

#ifdef DEBUG
//! Asserts that the thread is in no quiescent wait and frees no retired declarations where Qore code is entered
/** With dbg_quiescent_wait_misuse() armed, a misuse is counted instead (qore#8758)
*/
DLLLOCAL void qore_quiescent_wait_check_entry(const char* what);
//! Returns the number of quiescent waits that the current thread is in (debug checks)
DLLLOCAL unsigned qore_quiescent_wait_depth();
//! Arms (\a arm true: returns 0) or disarms (returns the misuses counted meanwhile) the count of misuses
DLLLOCAL int64 qore_dbg_quiescent_wait_misuse(bool arm);
//! Returns true while the current thread frees retired declarations (qore_type_retirement_free())
DLLLOCAL bool qore_type_retirement_is_freeing();
//! Arms (\a arm true) or disarms the debug setting of errno by every free of retired declarations; returns the
//! previous setting (dbg_type_retirement_clobber_errno())
DLLLOCAL bool qore_dbg_type_retirement_clobber_errno(bool arm);
#endif

//! Enters (\a delta 1) or leaves (\a delta -1) a frame that holds a type read through a derived type across the code
//! that it runs (issue #6419): the waits of the thread are not quiescent (see QoreTypeQuiescentWaitHelper) while it
//! runs one
DLLLOCAL void qore_type_unsafe_frame_add(int delta);
//! Returns the number of such frames that the current thread runs (debug checks and tests)
DLLLOCAL unsigned qore_type_unsafe_frames();

#ifdef DEBUG
//! Returns true if the current thread has thread data and publishes no epoch of type retirement (issue #6419)
DLLLOCAL bool qore_thread_has_no_type_epoch();

//! Temporarily clears the calling thread's published type retirement epoch without entering a quiescent wait
//! (debug builds only, for dbg_type_delete_quiescent() simulating deletion from a thread outside Qore code;
//! issue #8442, qore#8758)
class QoreDbgNoTypeEpochHelper {
public:
    DLLLOCAL QoreDbgNoTypeEpochHelper() noexcept;
    DLLLOCAL ~QoreDbgNoTypeEpochHelper() noexcept;

    QoreDbgNoTypeEpochHelper(const QoreDbgNoTypeEpochHelper&) = delete;
    QoreDbgNoTypeEpochHelper& operator=(const QoreDbgNoTypeEpochHelper&) = delete;

private:
    std::atomic<uint64_t>* slot = nullptr;
};

//! Waits until the thread \a tid has entered \a count builtin waits (QoreTypeQuiescentWaitHelper) or the timeout
//! has passed; returns true in the first case (debug builds, for the tests of issue #6419)
DLLLOCAL bool qore_type_dbg_wait_entered(int tid, int64 count, int64 timeout_ms);

//! Returns the number of builtin waits (QoreTypeQuiescentWaitHelper) that the thread \a tid has entered, or -1 if
//! there is no such thread (debug builds, for the tests of issue #6419)
DLLLOCAL int64 qore_type_dbg_wait_entries(int tid);
#endif

//! qore_cancellable_poll() as a quiescent wait (see QoreTypeQuiescentWaitHelper), for the waits of builtins made for
//! the program: file, stream and backquote I/O (issue #6419)
static inline int qore_quiescent_cancellable_poll(struct pollfd* fds, unsigned nfds, int timeout_ms,
        ExceptionSink* xsink, const char* operation) {
    QoreTypeQuiescentWaitHelper qwh;
    return qore_cancellable_poll(fds, nfds, timeout_ms, xsink, operation);
}

//! A thread's entry into a Program, counted with its thread count, which is left with
//! qore_program_private::decThreadCount(*pgm, tid, xsink)
struct QoreReferenceProgramEntry {
    //! the Program entered, or nullptr if none was
    QoreProgram* pgm = nullptr;
    //! the thread's TID; set if \a pgm is
    int tid;
};

class ProgramThreadCountContextHelper {
public:
    //! Tag for RuntimeReferenceHelperBase resolving a reference whose Program may already be held in tidmap (qore#8252)
    struct ReferenceReentry {};

    DLLLOCAL ProgramThreadCountContextHelper() = default;
    //! Enters the Program (see set())
    /** Always inlined: the calls that enter a Program on every call (a method call of the IR interpreter, for
        example) then initialize the helper in place, and the inlining does not depend on the size of the code around
        it (qore#7009)
    */
    DLLLOCAL __attribute__((always_inline)) ProgramThreadCountContextHelper(ExceptionSink* xsink, QoreProgram* pgm,
            bool runtime) {
        set(xsink, pgm, runtime);
    }
    //! Notes that the Program was entered for the destructor that is about to run
    /** Its code can have the slice then, see QoreSandboxBudgetStack::noteDestructorEntry()
    */
    DLLLOCAL void noteDestructorEntry() {
        if (restore) {
            noteDestructorEntryIntern();
        }
    }
    //! Enters the Program for reference resolution, permitting re-entry under an existing tidmap hold (qore#8252)
    DLLLOCAL ProgramThreadCountContextHelper(ExceptionSink* xsink, QoreProgram* pgm, bool runtime, ReferenceReentry) {
        setForReference(xsink, pgm, runtime);
    }
    //! Enters the Program with setHeld() if \a held, otherwise with set(); always inlined, as the constructor above
    DLLLOCAL __attribute__((always_inline)) ProgramThreadCountContextHelper(ExceptionSink* xsink, QoreProgram* pgm,
            bool runtime, bool held) {
        if (held) {
            setHeld(xsink, pgm);
        } else {
            set(xsink, pgm, runtime);
        }
    }
    //! enters the Program of a method of the given object, as set() with the object does
    DLLLOCAL ProgramThreadCountContextHelper(ExceptionSink* xsink, QoreProgram* pgm, bool runtime,
            const QoreObject* obj) {
        set(xsink, pgm, runtime, obj);
    }
    DLLLOCAL ~ProgramThreadCountContextHelper();

    //! enters the Program; a C++ exception of the entry (std::bad_alloc) is raised in \a xsink as a Qore exception
    /** The entry leaves the thread as it was, enterFailed() is true, and the exception is \c THREAD-ENTRY-HANDLER-ERROR
        if the entry handler failed, otherwise \c PROGRAM-ENTRY-ERROR; if \a xsink already holds an exception, as when
        a destructor runs while an exception propagates, no other is added.  The calls that the interpreter makes into
        other Programs have nothing above them that converts a C++ exception, which would end the process (issue
        #6255).
    */
    DLLLOCAL void set(ExceptionSink* xsink, QoreProgram* pgm, bool runtime);

    //! enters the Program for reference resolution, permitting re-entry when the thread is already in tidmap (qore#8252)
    DLLLOCAL void setForReference(ExceptionSink* xsink, QoreProgram* pgm, bool runtime);

    //! enters the Program at run time as set() does, for a call that holds the Program already
    /** The caller holds the Program for the whole call with QoreNativeCallProgramPin::pin() (QoreNativeCallProgramPin::
        held()): the thread is counted in it (or entered it without the count as a module's Program), so the entry
        takes no count of its own, unless code is parsed in the Program, whose refusal of runtime entries the counted
        entry decides (see setOtherProgram()); everything else (the switch to the Program's context, its entry handler,
        its sandbox budgets and refusals) is as for set()
    */
    DLLLOCAL void setHeld(ExceptionSink* xsink, QoreProgram* pgm);

    //! enters the Program of a method of \a obj as set() does
    /** If the call switches to the Program and the object is a capability (lent by the host, qore#7052), the context
        entered is marked as a grant that the caller walk stops at (see ThreadData::CapabilityFrame); a call within the
        Program, the usual case, does nothing more than set()
    */
    DLLLOCAL void set(ExceptionSink* xsink, QoreProgram* pgm, bool runtime, const QoreObject* obj);

    //! enters the Program as set() does, except that a C++ exception of the entry propagates
    /** For the C++ API (QoreExternalProgramContextHelper): the exception propagates once the thread is as it was
        (issue #6198); the helper's destructor then finds nothing to undo.
    */
    DLLLOCAL void setRethrow(ExceptionSink* xsink, QoreProgram* pgm, bool runtime, bool held = false,
            bool allow_existing_tidmap = false);

    //! Returns the data of the thread in the Program of the given frame and the index of the frame there
    /** @param frame the frame, counted from the caller of the builtin function that looks it up; set to its index
        on the stack of local variables of the data returned
        @param xsink for an exception
        @param aot_code if not null, set to true if the frame runs AOT-compiled native code, or if it is not known
        whether it does (see qore_is_aot_code_location()), false if it runs in the AST or the IR interpreter
        @param frame_pgm if not null, set to the Program of the frame if the data is returned

        @return the data, or nullptr if the frame cannot be accessed or does not exist
    */
    DLLLOCAL static ThreadLocalProgramData* getContextFrame(int& frame, ExceptionSink* xsink,
            bool* aot_code = nullptr, QoreProgram** frame_pgm = nullptr);

    DLLLOCAL bool isFirstThreadLocalProgramData(const ThreadLocalProgramData* tlpd) const;

    //! returns true if set() switched to the Program or entered it without a switch; false if it did neither, as when
    //! entering the Program failed with an exception
    DLLLOCAL bool entered() const {
        return restore || entry_frame.isActive();
    }

    //! marks the context as the one that runs the top-level code of the Program
    /** The top-level code has no frame boundary: its frame is the bottom of the thread's local variable stack in the
        Program, below the frames of the calls it makes (see getContextFrame()); when the Program is already on the
        thread's stack (its top-level code runs again in a call that it makes), that bottom belongs to the first entry
        into the Program, and the frame of the top-level code is that of the call
    */
    DLLLOCAL void setTopLevel();

    //! returns the program active before this context was entered
    DLLLOCAL QoreProgram* getOldProgram() const {
        return old_pgm;
    }

    //! returns the enclosing context helper (the one active before this one)
    DLLLOCAL const ProgramThreadCountContextHelper* getOldContext() const {
        return old_ctx;
    }

    //! returns the thread's data in the Program active before this context was entered; only for a context that
    //! switched the Program (one on the thread's chain)
    DLLLOCAL ThreadLocalProgramData* getOldThreadData() const {
        return old_tlpd;
    }

    //! makes the context the record of a Program that is made current, but not entered, while an object is created
    //! (QoreReceiverCallerCreationScope; qore#9565)
    /** The lookups of the calling code then find the thread's current Program behind the new one, as after an entry.
        Nothing that an entry does is done: no thread count, call budget, thread entry handler, thread initialization or
        debugger notification; no code of the Program may run.  The destructor does nothing: the caller switches the
        thread and restores it.

        @param td the current thread's data, before the switch
        @param provenance see getOldProvenance(): the innermost frame that was applied before the Program would have
        been entered
    */
    DLLLOCAL void setCreationRecord(const ThreadData* td, const QoreSandboxProvenanceHelper* provenance);

    //! returns the innermost sandbox provenance frame of the thread when the context switched the Program (qore#7302)
    /** The provenance frames applied since were applied while the code of this context's Program, or of code that it
        called, ran (see qore_get_immediate_caller())
    */
    DLLLOCAL const QoreSandboxProvenanceHelper* getOldProvenance() const {
        return old_provenance;
    }

    //! Hands the thread count that set() took in the Program over to the caller
    /** The caller leaves the Program with qore_program_private::decThreadCount(); the context is still restored
        when the helper is destroyed, without leaving the Program.  Used to keep the Program of a reference entered
        until its lvalue has been used (see LValueHelper::adoptReferenceProgram()).

        If set() entered a Program with module lifetime without its thread count (see qore_module_uncounted_entry()),
        the thread count is taken here, so that the module cleanup also waits for the use of the lvalue after the
        context is restored, which leaves the uncounted entry; see takeModuleThreadCount()

        @return the Program entered, with no Program if set() did not enter it (it was already in it, or the entry
        failed)
    */
    DLLLOCAL QoreReferenceProgramEntry takeThreadCount() {
        QoreReferenceProgramEntry rv;
        if (thread_count_incremented) {
            thread_count_incremented = false;
            rv.pgm = count_pgm;
            rv.tid = count_tid;
        } else if (module_uncounted) {
            takeModuleThreadCount(rv);
        }
        return rv;
    }

    //! Hands the thread count that set() took over to the caller as takeThreadCount() does, but takes none
    /** If set() entered a Program with module lifetime without its thread count, no count is taken: such a Program is
        deleted only by the module cleanup, not by code (qore#9890)

        @return the Program entered, with no Program if set() took no thread count
    */
    DLLLOCAL QoreReferenceProgramEntry takeCountedEntry() {
        return thread_count_incremented ? takeThreadCount() : QoreReferenceProgramEntry();
    }

    //! Returns true if set() raised an exception: the thread did not enter the Program, or its entry or thread
    //! initialization code failed
    //! Counts the thread in the Program that compiled the code that runs in the Program of this context (qore#7202)
    /** Code compiled in one Program that runs in another does not enter the Program that compiled it, while it refers
        to what is deleted with it (functions, classes, constants, types): the hold makes the deletion of that Program
        wait for the code as for a call that runs in it, and a deletion by the code itself is deferred until the
        context is left (qore_program_private::deferDerefIfRunning()); it is released when the context is left.  Only
        for a context that did not switch the Program and took no thread count (the Program of the code was entered
        by the call already)

        @return 0 for OK, -1 with PROGRAM-ERROR raised if the Program cannot be entered (its deletion has started, or
        code is parsed in it)
    */
    DLLLOCAL QORE_INTERN_NOINLINE int holdForeignCodeProgram(QoreProgram* code_pgm, ExceptionSink* xsink);

    DLLLOCAL bool enterFailed() const {
        return failed;
    }

    //! returns true if a lookup found at generation \a gen that neither \a cur_pgm, the thread's current Program, nor
    //! any Program left by this context or an enclosing one has a sandbox manager (see qore_sandbox_manager_generation)
    /** The Programs left by the contexts of the chain do not change while this context is entered, and a Program that
        gets a manager increments the generation, so the lookup of the thread's sandbox manager need not check them
        again (a cancellation point runs it on every loop iteration)
    */
    DLLLOCAL bool sandboxChainClear(const QoreProgram* cur_pgm, uint64_t gen) const {
        return sandbox_clear_gen == gen && sandbox_clear_pgm == cur_pgm;
    }

    //! records that a lookup made at generation \a gen found no sandbox manager on the chain; see sandboxChainClear()
    DLLLOCAL void setSandboxChainClear(const QoreProgram* cur_pgm, uint64_t gen) const {
        sandbox_clear_pgm = cur_pgm;
        sandbox_clear_gen = gen;
    }

private:
    //! raises AOT-FRAME-ERROR if a frame up to the given one is a call without a frame of its own; see lib/thread.cpp
    DLLLOCAL static int checkFramelessCalls(ThreadData* td, int frame, ExceptionSink* xsink,
            const QoreProgramLocation*& frame_loc);

protected:
    // a context is created on every call; the members without an initializer are written by set() before they are
    // read: those of a switch (read only while restore is set, for the contexts on the thread's chain), xsink in
    // every path of set() that enters the Program, and the saved deferral depths by suspendDeferral()
    //! see sandboxChainClear(); written and read by the thread itself only, set when set() switches the Program
    mutable const QoreProgram* sandbox_clear_pgm;
    mutable uint64_t sandbox_clear_gen;
    //! the data of the thread, which set() entered the Program in, or nullptr if set() did nothing
    ThreadData* ctx_td = nullptr;
    QoreProgram* old_pgm = nullptr;
    //! the Program that set() counted the thread in, or entered without its thread count (module_uncounted); set,
    //! and read, only if thread_count_incremented or module_uncounted
    QoreProgram* count_pgm;
    ThreadLocalProgramData* old_tlpd;
    ProgramThreadCountContextHelper* old_ctx;
    //! the innermost sandbox provenance frame of the thread when set() switched the Program; see getOldProvenance()
    const QoreSandboxProvenanceHelper* old_provenance;
    //! receives the exceptions of clearing a Program deleted while this context ran its code
    ExceptionSink* xsink;
    //! the thread's entry into the Program, for its thread entry and exit handlers
    /** The members after it are placed in its tail padding (no_unique_address; the frame is not trivially copyable,
        so the ABI reuses its padding): the helper is in the frame of every call that enters a Program, including the
        frames of the IR interpreter's recursion (see the static_assert after the class; qore#7302, AOT3 fault d)
    */
    [[no_unique_address]] ThreadEntryHandlerFrame entry_frame;
    //! the TID of the thread in \a count_pgm; set, and read, only if thread_count_incremented or module_uncounted
    int count_tid;
    // frame count of tlpd when context is started
    int save_frameCount;
    int old_frameCount;
    //! the cancellation-deferral depths of the thread, saved while code of a sandboxed Program runs
    // the depths of the thread's deferrals and cleanups (ThreadData::cancel_defer_count, dtor_cancel_defer_count), in
    // one word: each level of them needs several hundred bytes of stack at least, so more than these bits hold cannot
    // nest
    uint64_t saved_defer : 20;
    uint64_t saved_dtor_defer : 22;
    uint64_t saved_exit_blocks : 22;
    bool restore = false;
    //! true if set() created the thread's local data of the Program, or if the context runs the top-level code of the
    //! Program in the thread's first entry into it (setTopLevel()): the context's bottom frame has no frame boundary
    bool init_tlpd = false;
    bool thread_count_incremented = false;
    //! true if the context entered a Program with module lifetime without its thread count; see
    //! qore_module_uncounted_entry()
    bool module_uncounted = false;
    //! the work that leaving the context does besides restoring a switch: a bitmask of EXIT_* values
    /** One byte that is tested once when the context is left, so that the contexts that have none cost nothing more
    */
    uint8_t exit_work = 0;
    //! exit_work: the cancellation deferral of the thread was suspended when the Program was entered
    static constexpr uint8_t EXIT_DEFER_SUSPENDED = 1;
    //! exit_work: the thread is counted in count_pgm, the Program that compiled the code that runs in this context's
    //! Program (see holdForeignCodeProgram())
    static constexpr uint8_t EXIT_FOREIGN_HOLD = 2;
    //! exit_work: the context entered a sandboxed Program: the cancellation scopes linked while it runs are released
    //! when it is left (see ThreadData::cancel_scope_call_depth)
    static constexpr uint8_t EXIT_SCOPE_BARRIER = 4;
    //! exit_work: the context pushed the record of a lent Program call (ThreadData::lent_program_info) when it entered
    //! a Program that module code created (see qore_program_private_base::module_created; qore#8703)
    static constexpr uint8_t EXIT_LENT_RECORD = 8;
    //! exit_work: the context set the Program of the thread's innermost cleanup (see qore_cleanup_is_governed())
    static constexpr uint8_t EXIT_CLEANUP_MARK = 16;

    //! set() raised an exception; see enterFailed()
    bool failed = false;

public:
    //! true if set() marked the context entered for a method of a lent object (see refreshCapability())
    DLLLOCAL bool capabilityMarked() const {
        return capability_marked;
    }

    //! makes the restrictions that the call of the method has set since the context was entered part of the state
    //! that the lent object's grant starts from (qore#8154)
    /** The method of a lent object lends the functional domains to the code that it was lent to: what counts inside the
        grant is what is set after it.  The runtime parse options override that the call of the method's code sets (the
        restrictions of its caller that module code runs with, see qore_set_user_call_runtime_po_override()) belongs to
        the call that the grant is made for, as when the call enters the module's Program with the override already set
        (CodeEvaluationHelper).  A call path that enters the object's context first and sets the override after it (the
        inline method call of the IR interpreter and the fast method calls of the JIT runtime) calls this once the
        override is set, so that it is not counted as the code inside the grant.  Does nothing if the context marked no
        capability.
    */
    DLLLOCAL void refreshCapability();

private:
    //! the part of set() after the check for a call within the current Program
    DLLLOCAL void setSlow(ExceptionSink* xsink, QoreProgram* pgm, bool runtime, bool held = false,
            bool allow_existing_tidmap = false);
    //! marks the context entered for a method of a lent object (qore#7052)
    DLLLOCAL void markCapability(const QoreObject* obj);

public:
    //! What code of the host that sandboxed code called has left after a limit (see ThreadData::takeHostRestCall())
    enum class HostRestState : unsigned char {
        //! called when a limit or an interrupt was pending for the calling code, which pays for the first call
        Unpaid,
        //! has calls of its own, none of which is taken: called when nothing was pending, or paid for
        Own,
        //! its calls are counted in QoreLimitCallState::host_rests
        Counted,
    };

    //! see host_rest_state
    DLLLOCAL HostRestState getHostRestState() const {
        return host_rest_state;
    }

    //! see host_rest_state
    DLLLOCAL void setHostRestState(HostRestState state) const {
        host_rest_state = state;
    }

    //! Decides host_rest_state again after a sandbox was applied to the thread
    /** For work that enters its Program before the sandbox of the code that started it is applied: this code pays for
        the first call, as when it makes the call itself
    */
    DLLLOCAL void noteSandboxApplied();

    //! Returns true if the context has switched the Program and is the innermost one of the thread, \a td
    DLLLOCAL bool isCurrentSwitch(const ThreadData* td) const;

private:
    //! decided when set() switches the Program, as what was pending for the calling code can be out of sight later: a
    //! limit can be found first in a Program that this code calls, where another interrupt is known already
    /** In one byte with capability_marked: the last byte of the class stays free for the members of the classes that
        have it as a base, which are in the frames of the same calls (see the static_assert after the class)
    */
    mutable HostRestState host_rest_state : 2 = HostRestState::Unpaid;
    //! true if markCapability() pushed the context's capability frame
    bool capability_marked : 1 = false;

private:
    //! restores the thread's context as it was before set() switched it
    DLLLOCAL void restoreContext();

    //! releases the thread count that set() took in \a pgm, or leaves the entry without it (module_uncounted)
    DLLLOCAL void releaseThreadCount(ThreadData* td, QoreProgram* pgm);

    //! the steps of setOtherProgram() once the thread's context is switched (the budgets, the deferral, the entry
    //! handler, the thread initialization code and the debugger); an exception that they raise is undone by the caller
    DLLLOCAL void enterSwitched(ThreadData* td, ExceptionSink* xsink, QoreProgram* pgm, qore_program_private* pp,
        bool runtime);

    //! The step of enterSwitched() for a Program with a sandbox manager: its budgets and the isolation of the
    //! thread's trusted build (qore#6536)
    /** Out of line, so that the entry of the many Programs without a manager stays small enough to be inlined into
        the calls that enter a Program

        @return true if the entry is refused (\c SANDBOX-ISOLATION-ERROR is raised and the context is restored)
    */
    DLLLOCAL __attribute__((noinline)) bool enterSandboxedProgram(ThreadData* td, ExceptionSink* xsink,
        qore_program_private* pp);

    //! Takes the thread count in the Program that set() entered without it (module_uncounted) for takeThreadCount()
    /** The entry without the thread count is still left when the context is restored
    */
    DLLLOCAL void takeModuleThreadCount(QoreReferenceProgramEntry& rv);

    //! Suspends every cancellation deferral of the thread while the code of a sandboxed Program runs
    /** Sandboxed code never runs with cancellation deferred: not when a trusted destructor calls it (a method a
        sandboxed subclass overrides, a callback), and not when trusted code runs it in a cleanup critical section
        (defer_thread_cancel(), QoreCancelDeferralHelper) or in thread teardown; see QoreDestructorCancelHelper and
        "Sandboxed code never runs deferred" in design/cooperative-cancellation.md
    */
    DLLLOCAL void suspendDeferral(ThreadData* td);

    //! Restores the deferral suspended by suspendDeferral() and releases the hold of holdForeignCodeProgram()
    DLLLOCAL void restoreDeferral() {
        if (exit_work) {
            finishExitWork();
        }
    }

    //! the part of restoreDeferral() for a context with exit work
    DLLLOCAL QORE_INTERN_NOINLINE void finishExitWork();

    //! switches the thread's context to a Program that is not its current one; see set()
    DLLLOCAL void setOtherProgram(ThreadData* td, ExceptionSink* xsink, QoreProgram* pgm, bool runtime, bool held,
            bool allow_existing_tidmap = false);

    //! Starts the call budgets of the sandbox managers of the Program entered (see setOtherProgram())
    /** Out of line, so that the entry into a Program that has no manager, almost every one, keeps no locals whose
        address is taken (and so no stack protector code)

        @return true if entry was refused (post-expiry cleanup budget exhausted; SANDBOX-TIMEOUT raised in \a xsink)
    */
    DLLLOCAL bool enterSandboxBudgets(ThreadData* td, qore_program_private* pp, ExceptionSink* xsink);

    //! see noteDestructorEntry()
    DLLLOCAL void noteDestructorEntryIntern();
};

//! The part that the Program that created a call reference takes in a call of the reference (qore#9709)
/** - A sandboxed Program makes the call, whoever calls the reference: for the length of the call, the thread enters the
      Program as it does for the Program's own code, a closure for example, and has its parse options: a builtin that
      the reference names runs no statement, which would set them.  Every decision about the calling code is then about
      this Program, and everything that the entry brings with it (thread entry handlers, sandbox budgets, no deferral
      of cancellation for restricted code) is that of a call of the Program's code.  A Program that was deleted is not
      entered: the call is refused, as that of its closure is.
    - Any other Program with thread entry handlers is counted as entered, and its handlers run before and after the
      target, each in a complete entry into the Program of its own; the target runs for the code that calls the
      reference.
    - No other Program takes part.

    The object is inactive until enter() is called.
*/
class QoreCallReferenceCreatorEntry {
public:
    DLLLOCAL QoreCallReferenceCreatorEntry() = default;

    DLLLOCAL ~QoreCallReferenceCreatorEntry() {
        if (td) {
            leave();
        }
    }

    QoreCallReferenceCreatorEntry(const QoreCallReferenceCreatorEntry&) = delete;
    QoreCallReferenceCreatorEntry& operator=(const QoreCallReferenceCreatorEntry&) = delete;

    //! starts the creating Program's part in the call
    /** @param td the data of the current thread
        @param pgm the Program that created the reference, which takes part in the call; the reference keeps it
        allocated
        @param xsink receives the exceptions of the entry, and of the exit when the object is destroyed

        @return 0 for OK, -1 if an exception was raised: the target must not be called

        @throw std::bad_alloc if the entry fails for lack of memory; the object's destructor undoes what was done
    */
    DLLLOCAL QORE_INTERN_NOINLINE int enter(ThreadData* td, QoreProgram* pgm, ExceptionSink* xsink);

private:
    //! enters a sandboxed creating Program for the call; returns -1 for an exception
    DLLLOCAL int enterProgram();
    //! enters the handler frame, which runs the entry handler in the creating Program; returns -1 for an exception
    // not inlined: its frame gives the entry handler less of the stack than the exit handler
    DLLLOCAL QORE_INTERN_NOINLINE int enterHandlers(ExceptionSink* xsink);
    //! runs the exit handler in the creating Program and exits the handler frame
    DLLLOCAL void exitHandlers() noexcept;
    //! undoes the entry in the reverse order
    DLLLOCAL QORE_INTERN_NOINLINE void leave() noexcept;

    ThreadData* td = nullptr;
    QoreProgram* pgm = nullptr;
    ExceptionSink* xsink = nullptr;
    //! for a Program that is not sandboxed and has thread entry handlers
    ThreadEntryHandlerFrame frame;
    //! for a sandboxed Program; restored after the Program is left
    RuntimeParseOptionsOverrideHelper po_override;
    //! for a sandboxed Program
    std::optional<ProgramThreadCountContextHelper> context;
    //! the run-time parse options of the thread and of its RuntimeConfig, with \c call_context_set
    QoreParseOptions old_po;
    QoreParseOptions old_rc_po;
    QoreProgram* old_call_context = nullptr;
    bool call_context_set = false;
    bool counted = false;
};

// the helper is in the frame of every call that enters a Program, and of each level of the IR interpreter's recursion
// (tryExecuteInterpreterInlineIRFunction(), try_dispatch_method_fast_borrow()): a member that makes it larger than
// 128 bytes on a 64-bit target grows those frames by 16 bytes, which recursion-frame-budget.qtest fails (qore#7302 had
// made it 136 bytes); put a new member in a hole, or make room for it
static_assert(sizeof(void*) != 8 || sizeof(ProgramThreadCountContextHelper) <= 128,
    "ProgramThreadCountContextHelper is larger than 128 bytes");

//! Only for the check that a class with ProgramThreadCountContextHelper as its base can use the last byte of it
/** UserVariantExecHelper and CodeEvaluationHelper do: without a free byte there they are 8 bytes larger, and so are
    the frames of every call of a function, a method or a closure
*/
struct ProgramThreadCountContextTailCheck : public ProgramThreadCountContextHelper {
    bool tail;
};
static_assert(sizeof(void*) != 8
    || sizeof(ProgramThreadCountContextTailCheck) == sizeof(ProgramThreadCountContextHelper),
    "ProgramThreadCountContextHelper has no free byte at its end for the classes that have it as a base");

class ConstantEntry;

//! Runs the initializer of a constant in the Program that declares it, if other code reads the constant first
/** A child Program shares the entries of the constants that it inherits, so the first read can come from code of another
    Program.  The value is the declaring Program's, for all of them: names, the current Program and the restrictions are
    those of that Program.

    Restricted code cannot be the one that decides the value for the others: if the reading code is restricted, the
    initializer does not run for it in another Program, and the constant stays as it is.  The constants of modules and of
    code compiled ahead of time are exempt, as the first read of them is a part of ordinary running
    (design/aot-constant-init-recovery.md): the initializer runs in the declaring Program with the restrictions of the
    reading code in addition.
*/
class ConstantInitProgramHelper {
public:
    //! @param xsink for the exceptions of the entry and of the release of the Program; must outlive the object
    DLLLOCAL ConstantInitProgramHelper(ExceptionSink* xsink) : xsink(xsink), pgm(xsink) {
    }

    //! Enters the declaring Program; nothing is done if the thread runs in it
    /** @param ce the constant
        @param compiled true if the initializer was compiled ahead of time

        @return 0 for OK, -1 if the initializer must not run, with an exception raised
    */
    DLLLOCAL int enter(const ConstantEntry& ce, bool compiled = false);

    //! Returns true if the code that runs on the thread is restricted in any way
    /** Used only for the initializers of constants.  Any of these counts, of all of the code on the thread's stack, as it
        is when the constant is read; true if it cannot be found out:
        - a sandbox manager, whatever it limits (files, network, time, memory or threads), also one that trusts its code
        - a Program that is marked as sandboxed
        - a parse option that restricts a functional domain
    */
    DLLLOCAL static bool readerIsRestricted();

    //! Returns true only if every restriction of the code that runs on the thread is one of the current Program itself
    /** For a failed initializer, which runs in the declaring Program: the restrictions of other code can have caused the
        failure, which is then not that of the constant.  The parse restrictions are found with the walk that
        \ref readerIsRestricted() uses, and those of the sandboxes at the same places: the Programs on the stack, code of
        another Program that runs in it, the class of the code, callers that a parse or a module load hid, the code that
        started the thread, and closures, call references and objects that restricted code created.  The Program itself
        and its classes do not count, but its restricted closures, references, objects and threads do, as a record of a
        sandbox does not tell for certain whose it is.  Returns false if it cannot be found out.
    */
    DLLLOCAL static bool restrictionsAreOwn();

private:
    ExceptionSink* xsink;
    // destroyed in reverse order: the Program is left before its reference is released
    ReferenceHolder<QoreProgram> pgm;
    std::optional<ProgramThreadCountContextHelper> context;
};

//! The initialization of a module's Program that a runtime parse or commit runs (qore#7289)
/** A module that is loaded at run time (Program::loadModule(), load_module()) is parsed and committed, and so
    initialized, while the call of the code that loads it runs: the thread's call Program context (see
    qore_get_call_program_context()) is still that of the loading code, which stays the caller of the initialization
    for the sandbox and the parse options of the calls that the initialization makes.  The frames of these calls name
    the Program of the code that makes them, the module's: a call made while the call context is the one that the
    loading code set is made by the code that runs in the current Program (see qore_module_init_frame_caller()).
*/
struct QoreModuleInitFrames {
    //! the module's Program being initialized, or nullptr
    const QoreProgram* pgm = nullptr;
    //! the call Program context when its initialization started
    const QoreProgram* call_ctx = nullptr;
};


//! Sets the initialization of a module's Program that the thread runs while a runtime parse or commit has switched
//! the thread to the Program (qore#7289); restores the previous setting when it goes out of scope
class QoreModuleInitFramesHelper {
public:
    DLLLOCAL QoreModuleInitFramesHelper() {
    }

    //! Sets the initialization of \a pgm if it is a module's Program; the call context is the thread's current one
    DLLLOCAL void set(QoreProgram* pgm);

    //! Restores the previous setting, if set() changed it
    DLLLOCAL void reset();

    DLLLOCAL ~QoreModuleInitFramesHelper() {
        reset();
    }

private:
    QoreModuleInitFrames old;
    bool active = false;
};

class ProgramRuntimeParseContextHelper {
protected:
    QoreProgram* old_pgm;
    //! the thread's local data before the switch, which the destructor restores
    ThreadLocalProgramData* old_tlpd;
    bool restore;
    //! the initialization of a module's Program that the switch starts (qore#7289)
    QoreModuleInitFramesHelper init_frames;

    //! switches the thread to the Program locked for parsing: the current Program and its thread-local data
    /** The thread's local data is switched with the current Program, as code of the Program can run under the parse
        context: it uses the Program's own data (qore#6537).  The switch is to the thread's existing data in the
        Program; if the thread has none there, the thread is left with no data, and it is not created here, nor is the
        Program's thread initialization code run: a runtime entry under the parse context creates it, and a
        parse-time entry needs none.  The destructor restores the data that the switch replaced.  It cannot fail
    */
    DLLLOCAL void switchTo(QoreProgram* pgm);

public:
    DLLLOCAL ProgramRuntimeParseContextHelper(ExceptionSink* xsink, QoreProgram* pgm);

    //! Takes the Program's parse lock without waiting if \a no_wait is true
    /** If another thread holds the parse lock, \c PROGRAM-ERROR is raised in \a xsink instead of waiting for it (see
        qore_program_private::tryLockParsing()); used where waiting could deadlock (see
        QoreModuleManager::issueRuntimeCmd())
    */
    DLLLOCAL ProgramRuntimeParseContextHelper(ExceptionSink* xsink, QoreProgram* pgm, bool no_wait);

    DLLLOCAL ~ProgramRuntimeParseContextHelper();
};

// ensures the program is locked for parsing and that thread-local data is available for execution at parse commit time
class ProgramRuntimeParseCommitContextHelper {
protected:
    QoreProgram* old_pgm;
    ThreadLocalProgramData* old_tlpd;
    //! the thread's entry into the Program, for its thread entry and exit handlers
    ThreadEntryHandlerFrame entry_frame;
    //! receives the exceptions of the exit handler
    ExceptionSink* xsink;
    bool restore;
    //! the Program whose parse lock the helper took for code that runs in it, without changing the thread's
    //! Program (issue #6568), or nullptr
    QoreProgram* locked_pgm = nullptr;
    //! the initialization of a module's Program that the switch starts (qore#7289)
    QoreModuleInitFramesHelper init_frames;

public:
    DLLLOCAL ProgramRuntimeParseCommitContextHelper(ExceptionSink* xsink, QoreProgram* pgm);
    DLLLOCAL ~ProgramRuntimeParseCommitContextHelper();
};

class ProgramRuntimeParseAccessHelper {
public:
    //! Enters the Program and switches to its context, unless it is the current Program
    /** @param xsink for the exception if the Program cannot be entered; also used to leave it
        @param pgm the Program
        @param read_only true if the thread only reads the committed data of the Program and runs none of its code (a
        method lookup): a Program that refuses runtime entry to the thread because code is parsed in it is then entered
        without switching to its context, so that its teardown waits for the thread (qore#6752)
        @param isolation_refused only with \a read_only: if not nullptr, a Program that the isolation of the thread's
        trusted build refuses (qore_sandbox_check_program_isolation()) raises no exception: it is entered without its
        context, and the flag is set, so that the caller decides whether to raise the refusal after its lookup, which
        then runs none of the Program's code with none of its context (qore#8174)
    */
    DLLLOCAL ProgramRuntimeParseAccessHelper(ExceptionSink* xsink, QoreProgram* pgm, bool read_only = false,
        bool* isolation_refused = nullptr);
    DLLLOCAL ~ProgramRuntimeParseAccessHelper();

protected:
    QoreProgram* old_pgm;
    //! the thread's local data before the switch, which the destructor restores
    ThreadLocalProgramData* old_tlpd;
    //! receives the exceptions of clearing a Program deleted while this context ran its code
    ExceptionSink* xsink;
    //! the Program that the thread entered, which it leaves in the destructor, or nullptr
    QoreProgram* count_pgm = nullptr;
    //! true if the thread switched to the Program's context
    bool restore;
};

//! Holds a read-only Program entry acquired during dynamic method lookup so the immediately following method call
//! can adopt the same entry instead of entering the target Program a second time (qore#8207)
class QoreProgramLookupEntry {
public:
    DLLLOCAL QoreProgramLookupEntry(ExceptionSink* xsink) : xsink(xsink) {
    }
    DLLLOCAL ~QoreProgramLookupEntry() {
        if (entered_pgm || active) {
            release();
        }
    }

    QoreProgramLookupEntry(const QoreProgramLookupEntry&) = delete;
    QoreProgramLookupEntry& operator=(const QoreProgramLookupEntry&) = delete;

    //! Enters \a pgm for read-only metadata lookup without switching the thread's Program context.
    /** @param isolation_refused if not nullptr, a Program that the isolation of the thread's trusted build refuses
        (qore_sandbox_check_program_isolation()) raises no exception: it is entered without context (the entry is
        never activated nor adopted by the call), and the flag is set, so that the caller decides whether to raise the
        refusal after its lookup, which runs none of the Program's code (qore#8174)

        @return 0 on success (including when \a pgm is already the current Program), -1 if an exception was raised
    */
    DLLLOCAL int enter(QoreProgram* pgm, QoreProgram* held_source_pgm = nullptr, bool* isolation_refused = nullptr);

    //! Publishes this entry on the current thread so ProgramThreadCountContextHelper::set() can adopt it.
    DLLLOCAL void activate();

    //! Releases any unadopted Program entry and unlinks from ThreadData::pending_program_entry.
    DLLLOCAL void release();

    //! Adopts the held entry into ProgramThreadCountContextHelper if it matches \a pgm.
    DLLLOCAL bool adopt(QoreProgram* pgm, QoreProgram*& out_count_pgm, int& out_count_tid,
        bool& out_thread_count_incremented, bool& out_module_uncounted);

    DLLLOCAL QoreProgram* getProgram() const {
        return entered_pgm;
    }

    DLLLOCAL QoreProgram* getHeldSourceProgram() const {
        return source_pgm;
    }

    DLLLOCAL bool hasContext() const {
        return with_context;
    }

    DLLLOCAL bool isEntered() const {
        return entered_pgm != nullptr;
    }

private:
    ThreadData* td = nullptr;
    QoreProgram* entered_pgm = nullptr;
    QoreProgram* source_pgm = nullptr;
    ExceptionSink* xsink = nullptr;
    QoreProgramLookupEntry* prev = nullptr;
    int entered_tid = 0;
    bool module_uncounted = false;
    bool with_context = false;
    bool active = false;
};

//! Returns true if the current thread has an active pending lookup Program entry (qore#8207)
DLLLOCAL bool qore_has_pending_program_entry();

//! Releases any active pending lookup Program entry on the current thread (used before side-effecting AST argument
//! evaluation so the caller does not hold target Program thread_count while arbitrary user code runs; qore#8207)
DLLLOCAL void qore_release_pending_program_entry();

//! Returns \a spgm if the current thread's active QoreProgramLookupEntry already holds a source-Program reference
//! to \a spgm on the caller's stack above CodeEvaluationHelper, else nullptr (qore#8207)
DLLLOCAL QoreProgram* qore_get_pending_source_program(const QoreProgram* spgm);

//! Enters the Program of the class of a native destructor without its context if the Program refuses runtime entry
/** A destructor implemented in C++ (a builtin or external destructor) runs none of the Qore code of the Program of its
    class; it only releases the object's private data, as the core does without entering the Program for a builtin
    class without a destructor, and for any class whose destructor fails.  While code is parsed in that Program
    (Program::parsePending() before Program::parseCommit(), or after Program::parseRollback() without
    \c PO_ALLOW_REPARSE), it refuses runtime entry, which made the destruction of the objects that module code created
    in it meanwhile raise \c PROGRAM-ERROR (module-python: the argument of a module command's exception, the constants
    of an import; qore#6752).  Such a destructor then runs in the caller's Program instead, as the destructor of a
    builtin class without a source Program does; the thread enters the class's Program without its context
    (qore_program_private::enterWithoutContextIfParseRefused()), so that the Program's teardown waits until the
    destructor has returned.  The thread that deletes the Program needs no entry, as for a reference
    (qore_reference_program_needs_entry()).

    A destructor implemented in Qore code is not affected: it enters the Program, which refuses it as before.
*/
class QoreNativeDestructorProgramEntry {
public:
    //! Creates the object without entering any Program; only the Program is initialized, as one is created for
    //! every destructor call
    DLLLOCAL QoreNativeDestructorProgramEntry() {
    }

    DLLLOCAL ~QoreNativeDestructorProgramEntry() {
        if (pgm) {
            leave();
        }
    }

    //! Returns true if the native destructor must run without the context of \a p, the Program of its class
    /** If so, the thread has entered \a p without its context, unless it is deleting it, until the destructor of this
        object
    */
    DLLLOCAL bool runWithoutContext(QoreProgram* p, ExceptionSink* xsink);

    DLLLOCAL QoreNativeDestructorProgramEntry(const QoreNativeDestructorProgramEntry&) = delete;
    DLLLOCAL QoreNativeDestructorProgramEntry& operator=(const QoreNativeDestructorProgramEntry&) = delete;

private:
    //! the Program that the thread entered, or nullptr; the other members are set when it is set
    QoreProgram* pgm = nullptr;
    //! receives the exceptions of leaving the Program
    ExceptionSink* xsink;
    int tid;

    DLLLOCAL void leave();
};

// raises STACK-LIMIT-EXCEEDED and returns -1 if the stack of the thread is exhausted; see thread.cpp
DLLLOCAL int check_stack(ExceptionSink* xsink);
//! the check at the start of each call of user code: check_stack(), and the limits and the interrupt of the sandbox
/** See "Calls after an exceeded limit" in design/sandbox-resource-limits.md

    @return 0 to make the call, -1 if an exception was raised
*/
DLLLOCAL int check_user_call(ExceptionSink* xsink);

//! Marks the exceptions that the thread creates while it exists as the first report of a limit or an interrupt
/** While a limit or an interrupt of its sandbox is pending, a thread can raise as many exceptions as there are calls on
    its stack, whose call stacks would take memory with the square of the depth; so only the first report has one (see
    qore_exceptions_without_call_stack())
*/
class DLLLOCAL QoreLimitReportHelper {
public:
    //! @param first true for the first report
    QoreLimitReportHelper(bool first);
    ~QoreLimitReportHelper();

    QoreLimitReportHelper(const QoreLimitReportHelper&) = delete;
    QoreLimitReportHelper& operator=(const QoreLimitReportHelper&) = delete;

private:
    bool old;
};

//! returns true if an exception that the thread creates now gets no call stack
/** The case while a limit of the thread's sandbox is exceeded, and once the thread's code knows of its interrupt, but
    for the first report (QoreLimitReportHelper)
*/
DLLLOCAL bool qore_exceptions_without_call_stack();

//! Returns true if an interrupt of a sandbox that the running code is in has been reported to the calling thread
/** Also returns true if there is no memory to look for one
*/
DLLLOCAL bool qore_thread_interrupt_reported();

//! as check_stack(), with the current thread's data (see take_runtime_call_location(void*))
DLLLOCAL int check_stack(void* thread_data_ptr, ExceptionSink* xsink);

// raises STACK-LIMIT-EXCEEDED and returns -1 if the stack of the thread cannot take \a reserve more bytes before its
// stack check would fail (the frame of a compiled function, qore#6414); see thread.cpp
DLLLOCAL int check_stack_reserve(ExceptionSink* xsink, size_t reserve);

//! Keeps the Program of a reference from being deleted while the reference's lvalue is used
/** A reference can outlive the Program whose lvalue it refers to: a function of the Program can return one, and the
    Program's variables and code are freed with the Program, while the reference keeps their addresses (its lvalue
    expression).  The reference keeps the Program allocated with a dependency reference (lvalue_ref::pgm), and its
    use enters the Program: a reference to a lvalue of a Program that is being deleted, or has been, raises
    PROGRAM-ERROR; its use entered the freed Program and crashed.

    The helper enters the Program without switching to it (qore_program_private::enterWithoutContext()) unless it is
    the current Program, which the thread is in, or one that the thread deletes, so that its teardown waits while the
    helper exists; RuntimeReferenceHelperBase enters it with its context.  An LValueHelper keeps the entry until the
    lvalue has been used (LValueHelper::keepReferenceProgram()): the teardown released the variable while another
    thread assigned it through a reference.
*/
class QoreReferenceProgramHelper {
public:
    //! Enters the Program of the reference; raises PROGRAM-ERROR in \a xsink if it is being deleted or has been
    /** @param r the reference
        @param xsink for exceptions; also used to leave the Program
    */
    DLLLOCAL QoreReferenceProgramHelper(const lvalue_ref& r, ExceptionSink* xsink);

    //! Leaves the Program if it was entered and not taken with release()
    DLLLOCAL ~QoreReferenceProgramHelper();

    DLLLOCAL QoreReferenceProgramHelper(const QoreReferenceProgramHelper&) = delete;
    DLLLOCAL QoreReferenceProgramHelper& operator=(const QoreReferenceProgramHelper&) = delete;

    //! Returns false if the reference's Program is being deleted or has been
    DLLLOCAL operator bool() const {
        return valid;
    }

    //! Returns the entry into the Program, which the caller leaves with qore_program_private::decThreadCount()
    DLLLOCAL QoreReferenceProgramEntry release() {
        QoreReferenceProgramEntry rv = entry;
        entry.pgm = nullptr;
        return rv;
    }

private:
    //! the entry into the Program, if any
    QoreReferenceProgramEntry entry;
    ExceptionSink* xsink;
    bool valid = true;
};

//! Keeps the Program that declared a member initializer from being deleted while the thread evaluates it
/** The member initializers of a hashdecl or class are code of the Program that declared them, but they are evaluated
    in the Program of the code that creates the hash or the object, which is another Program for a hashdecl or class
    inherited or imported by another Program, or for a typed hash whose type another Program gets from a value (with
    the reflection API).  The code of the initializers, such as the function entries of their calls, is freed with
    their Program: an initializer evaluated after that Program had been deleted crashed.

    The helper enters the declaring Program without switching to it (qore_program_private::enterWithoutContext()),
    so that its teardown waits until the initializer has been evaluated, unless it is the current Program, which the
    thread is in, one that the thread deletes, or a Program with module lifetime; entering a Program that is being
    deleted, or has been, raises \c PROGRAM-ERROR.  See typed_hash_decl_private::enterSourceProgram() and
    qore_class_private::enterSourceProgramForInit().
*/
class QoreDeclaringProgramHelper {
public:
    DLLLOCAL QoreDeclaringProgramHelper() = default;

    //! Leaves the Programs entered, if any
    DLLLOCAL ~QoreDeclaringProgramHelper() {
        reset();
    }

    DLLLOCAL QoreDeclaringProgramHelper(const QoreDeclaringProgramHelper&) = delete;
    DLLLOCAL QoreDeclaringProgramHelper& operator=(const QoreDeclaringProgramHelper&) = delete;

    //! Enters the Program identified by its address and ID, which can have been deleted
    /** @param p the Program; it is not dereferenced unless it is still registered with the ID given or is the
        current Program
        @param id the Program's ID, which tells it from a later Program at the same address
        @param module_lifetime set once the Program is found to have module lifetime, so that later calls need neither
        the lock nor a reference to it
        @param xsink for the \c PROGRAM-ERROR exception raised if the Program is being deleted, or has been; may be
        nullptr, in which case no exception is raised

        @return 0 for OK, -1 if the Program is being deleted, or has been

        If the helper holds a Program already, it holds this one as well
    */
    DLLLOCAL int enter(QoreProgram* p, qore_program_id_t id, std::atomic<bool>& module_lifetime,
            ExceptionSink* xsink);

    //! Takes over a reference to a Program and enters it
    /** @param p the Program, referenced; the reference is released with the helper, or here if the Program cannot be
        entered
        @param xsink for the \c PROGRAM-ERROR exception raised if the Program is being deleted, or has been; may be
        nullptr

        @return 0 for OK, -1 if the Program is being deleted, or has been
    */
    DLLLOCAL int enterReferenced(QoreProgram* p, ExceptionSink* xsink);

    //! Leaves the Programs entered, if any
    DLLLOCAL void reset() {
        next.reset();
        if (pgm) {
            leave();
        }
    }

    //! Raises the \c PROGRAM-ERROR exception for a declaring Program that has been deleted, if \a xsink is not null
    /** @param id the ID of the Program; see qore_refuse_deleted_module_program()
        @param xsink for the exception; may be nullptr

        @return -1
    */
    DLLLOCAL static int raiseDeleted(qore_program_id_t id, ExceptionSink* xsink);

private:
    //! the Program entered and referenced, if any
    QoreProgram* pgm = nullptr;
    //! the thread's TID; set if \a pgm is
    int tid;
    //! the sink given when the Program was entered, used to leave it; may be nullptr
    ExceptionSink* leave_xsink = nullptr;
    //! holds the other Programs entered, if any; left before \a pgm
    std::unique_ptr<QoreDeclaringProgramHelper> next;

    //! Leaves the Program entered and releases the reference to it
    DLLLOCAL void leave();
};

class QoreStatementTempScope;

//! makes the thread have no temp scope of a statement and returns the innermost one (see QoreStatementTempScope)
DLLLOCAL QoreStatementTempScope* qore_suspend_statement_temp_scope();
//! makes the scope returned by qore_suspend_statement_temp_scope() the innermost temp scope of the thread again
DLLLOCAL void qore_resume_statement_temp_scope(QoreStatementTempScope* scope);

//! suspends the temp scope of the statement being executed while a reference is resolved
/** The lvalue expression of a reference is evaluated in the context of the code that created the reference
    (RuntimeReferenceHelperBase); a read through the reference is a read of the variable that holds the reference,
    which the statement holds as a whole if it gives the code a reference of its own (VarRefNode::evalImpl()), so the
    reads and the temporaries of the lvalue expression are released when the reference is resolved: they are not
    temporaries of the statement, which the other execution modes do not keep either, as they resolve the reference
    with no temp scope of the AST interpreter (qore_local_reference_eval())
*/
class QoreStatementTempScopeSuspension {
public:
    DLLLOCAL QoreStatementTempScopeSuspension() : scope(qore_suspend_statement_temp_scope()) {
    }

    DLLLOCAL ~QoreStatementTempScopeSuspension() {
        qore_resume_statement_temp_scope(scope);
    }

private:
    QoreStatementTempScope* scope;

    DLLLOCAL QoreStatementTempScopeSuspension(const QoreStatementTempScopeSuspension&) = delete;
    DLLLOCAL QoreStatementTempScopeSuspension& operator=(const QoreStatementTempScopeSuspension&) = delete;
};

//! Returns true if the current thread must enter a reference's Program to use the reference's lvalue
/** It need not if the Program is its current Program, which it is in, or one that it deletes (see
    qore_program_torn_down_by_current_thread()); one lookup of the thread's data

    @param p the reference's Program
    @param tid set to the thread's TID if the return value is true
*/
DLLLOCAL bool qore_reference_program_needs_entry(const QoreProgram* p, int& tid);

//! Holds the Program of user code that native code calls without switching to the Program, for the whole call
/** The fast paths of native code call a closure without the generic call path: they read the closure's variant (its
    signature, its parameters' local variables and its IR) and run it inline, or enter its Program only after those
    reads (see execClosureDirect_t() in JITRuntime.cpp).  A closure keeps its code allocated, but not the data that
    its Program deletes with itself (the local variables of its code, the types of its classes), and a thread that
    calls it from another Program is not counted in its Program: the deletion of the Program, by another thread,
    neither waited for the call nor refused it once the call had started.  The call therefore holds the Program
    first, as the generic call path enters it first: it counts the thread in the Program without switching to it
    (qore_program_private::enterWithoutContext()), so that the deletion waits for the call, and a Program whose
    deletion has started refuses the call, which then takes the generic call path, which refuses it with
    \c PROGRAM-ERROR.

    The call needs no hold when the Program is the one that the thread has entered (its current Program, where it
    runs the Program's code), or a Program that the thread deletes (see qore_reference_program_needs_entry()).  A
    module's Program (module lifetime) is held as ProgramThreadCountContextHelper::setOtherProgram() enters it: with
    an entry without the thread count (qore_module_uncounted_entry()), which the module cleanup waits for before it
    deletes the Programs of the modules, or with the thread count once those entries have stopped; once the cleanup
    has closed the Programs of the modules to other threads, the hold is refused.
*/
class QoreNativeCallProgramPin {
public:
    DLLLOCAL QoreNativeCallProgramPin() = default;

    //! leaves the Program if it was held
    DLLLOCAL ~QoreNativeCallProgramPin() {
        if (pgm) {
            release();
        }
    }

    DLLLOCAL QoreNativeCallProgramPin(const QoreNativeCallProgramPin&) = delete;
    DLLLOCAL QoreNativeCallProgramPin& operator=(const QoreNativeCallProgramPin&) = delete;

    //! Holds the given Program of the code to call if the call needs it; never throws
    /** @param p the Program of the closure to call (the closure's own Program); a closure without a Program, which
        is not expected, takes the generic call path
        @param xsink the exception sink of the call: the exceptions of destructors that run when the hold is
        released (the thread deleted the Program during the call) go there; must outlive the hold

        @return true if the call can be made (the Program is held, or needs no hold), false if it takes the generic
        call path: the Program's deletion has started, or the thread could not be counted in it
    */
    DLLLOCAL bool pin(QoreProgram* p, ExceptionSink* xsink);

    //! returns true if the Program is held (the thread did not need a hold for it otherwise)
    DLLLOCAL bool held() const {
        return pgm;
    }

private:
    //! the Program held, or nullptr
    QoreProgram* pgm = nullptr;
    // tid and xsink are written when the Program is held with the thread count, and read only then: a call within
    // the thread's current Program, the usual case, initializes nothing else
    //! the TID that the thread was counted with, or -1 if the Program, a module's, is held with an entry without the
    //! thread count (qore_module_uncounted_entry())
    int tid;
    //! the exception sink of the call
    ExceptionSink* xsink;

    //! calls the debug hook of a test once the Program is held (debug builds only)
    DLLLOCAL static void dbgEntered(QoreProgram* p);

    //! holds a Program that is not the thread's current Program (see pin())
    DLLLOCAL QORE_INTERN_NOINLINE bool pinOther(QoreProgram* p, ThreadData* td, ExceptionSink* xsink);

    //! leaves the Program held
    DLLLOCAL void release();
};

//! registers a function that releases an object of the calling thread when the Qore thread's data is deleted
/** The function runs on the thread that registered it, when the thread ends (or, for the main thread, when
    qore_cleanup() deletes the thread data), before the thread's thread-local destructors.

    @return 0 if the function was registered; 1 if the thread has no thread data, as after qore_cleanup(), and nothing
    was registered (nothing will release the object then); -1 if the registration could not be allocated, and nothing
    was registered (the caller must not keep the object, as the thread would never release it)

    @see QoreThreadLocalObject
*/
DLLLOCAL int qore_thread_add_exit_cleanup(void (*fn)(void*), void* data);

#ifdef DEBUG
//! Debug-only: makes QoreThreadLocalObject::getNoThrow() fail to allocate an object in the calling thread
/** For the tests of the callers' handling of an allocation failure; see qore_thread_test_alloc_fails()
*/
DLLLOCAL void qore_thread_test_set_alloc_fails(bool fails);

//! Debug-only: returns true if QoreThreadLocalObject::getNoThrow() fails to allocate an object in the calling thread
DLLLOCAL bool qore_thread_test_alloc_fails();

//! Debug-only: makes qore_thread_add_exit_cleanup() fail with -1 (an allocation failure) in the calling thread
/** For the tests of the handling of a registration that cannot be allocated (QoreThreadLocalObject)
*/
DLLLOCAL void qore_thread_test_set_exit_cleanup_fails(bool fails);
#endif

//! records in the thread's data that it deletes a Program's data, which qore_reference_program_needs_entry() reads
/** @return false if the thread has no data (it is not recorded then)
*/
DLLLOCAL bool qore_thread_program_teardown_enter();
//! records in the thread's data that it has deleted a Program's data; only after qore_thread_program_teardown_enter()
//! returned true
DLLLOCAL void qore_thread_program_teardown_leave();

class RuntimeReferenceHelperBase {
public:
    DLLLOCAL RuntimeReferenceHelperBase(const lvalue_ref& r, ExceptionSink* n_xsink)
            : ref(&r), pch(n_xsink, r.pgm, true, ProgramThreadCountContextHelper::ReferenceReentry{}) {
        // the reference's Program is allocated while the reference exists (see lvalue_ref::pgm); a Program that is
        // being deleted refuses the entry with PROGRAM-ERROR.  Read from the helper, which is cheaper than the
        // exception sink: a reference to a lvalue of the current Program costs only this test
        if (pch.enterFailed()) {
            ref = nullptr;
            valid = false;
            return;
        }
        // skip the class-context switch for references whose path has no member dereference (qore#8736)
        if (r.has_member_path) {
            osh.emplace(r.self, r.cls_own_use_only ? r.getUseClass(runtime_get_class()) : r.cls);
        }
        //printd(5, "RuntimeReferenceHelperBase::RuntimeReferenceHelperBase() this: %p vexp: %p %s %d\n", this,
        //  r.vexp, get_type_name(r.vexp), get_node_type(r.vexp));
        // a reference is resolved by evaluating its lvalue expression, which can be a reference itself; each step of a
        // chain of references recurses, so the stack is checked here, as a recursion that passes on a reference makes
        // the chain as long as the recursion is deep, and resolving it at the deepest call overflowed the stack instead
        // of raising STACK-LIMIT-EXCEEDED where the frames are large
        if (check_stack(n_xsink)) {
            ref = nullptr;
            valid = false;
            return;
        }
        if (thread_ref_set(&r)) {
            ref = nullptr;
            n_xsink->raiseException("CIRCULAR-REFERENCE-ERROR", "a circular lvalue reference was detected");
            valid = false;
        }
    }

    DLLLOCAL ~RuntimeReferenceHelperBase() {
        if (ref)
            thread_ref_remove(ref);
    }

    DLLLOCAL operator bool() const {
        return valid;
    }

    //! Hands the entry into the reference's Program over to the caller, which leaves it with decThreadCount()
    /** see ProgramThreadCountContextHelper::takeThreadCount(); no Program if the thread was not counted in it (it was
        already in the Program, as the current Program)
    */
    DLLLOCAL QoreReferenceProgramEntry takeProgramEntry() {
        return pch.takeThreadCount();
    }

protected:
    //! the reference is resolved with no temp scope of a statement; constructed first, so it is restored last
    QoreStatementTempScopeSuspension temps_suspension;
    const lvalue_ref* ref;
    ProgramThreadCountContextHelper pch;
    std::optional<ObjectSubstitutionHelper> osh;
    bool valid = true;
};

class RuntimeReferenceHelper : public RuntimeReferenceHelperBase {
public:
    DLLLOCAL RuntimeReferenceHelper(const ReferenceNode& r, ExceptionSink* n_xsink)
            : RuntimeReferenceHelperBase(*lvalue_ref::get(&r), n_xsink) {
    }

    DLLLOCAL RuntimeReferenceHelper(const lvalue_ref& r, ExceptionSink* n_xsink)
            : RuntimeReferenceHelperBase(r, n_xsink) {
    }
};

class ArgvContextHelper {
public:
    DLLLOCAL ArgvContextHelper(QoreListNode* argv, ExceptionSink* n_xsink);
    // calls deref(xsink) on list in destructor
    DLLLOCAL ~ArgvContextHelper();

    //! releases the implicit arguments that the helper set before it is destroyed, in the frame of the call, as the
    //! AST interpreter releases them (issue #5882); the destructor restores the caller's
    DLLLOCAL void releaseArgv();

private:
    QoreListNode* old_argv;
    ExceptionSink* xsink;
};

class SingleArgvContextHelper {
public:
    // any reference in val will be overtaken by the SingleArgvContextHelper object
    DLLLOCAL SingleArgvContextHelper(QoreValue val, ExceptionSink* n_xsink);
    // calls deref(xsink) on list in destructor
    DLLLOCAL ~SingleArgvContextHelper();

private:
    QoreListNode* old_argv;
    ExceptionSink* xsink;
};

class ImplicitElementHelper {
public:
    DLLLOCAL ImplicitElementHelper(int n_element) : element(save_implicit_element(n_element)) {
    }
    DLLLOCAL ~ImplicitElementHelper() {
        save_implicit_element(element);
    }

private:
    int element;
};

class CodeContextHelper : public CodeContextHelperBase {
public:
    DLLLOCAL CodeContextHelper(ExceptionSink* xs, int t, const char* c, QoreObject* obj = nullptr,
            const qore_class_private* cls = nullptr, bool ref_obj = true) :
        CodeContextHelperBase(c, obj, cls, xs, ref_obj, t == CT_USER) {
    }
};

DLLLOCAL void init_qore_threads();
DLLLOCAL QoreNamespace* get_thread_ns(QoreNamespace& qorens);
DLLLOCAL void delete_qore_threads();
DLLLOCAL QoreListNode* get_thread_list(ExceptionSink* xsink);
//! Returns the number of threads that the calling code sees: all for trusted code, those of its own tenant for
//! sandboxed code (qore#6750)
DLLLOCAL unsigned qore_get_visible_thread_count(ExceptionSink* xsink);
DLLLOCAL QoreHashNode* getAllCallStacks(ExceptionSink* xsink);
//! Returns the call stack of the current thread as the calling code sees it (see QoreCallStackLocationView), or
//! nullptr if an exception was raised in \a xsink (out of memory; qore#9255)
DLLLOCAL QoreListNode* qore_get_thread_call_stack(ExceptionSink* xsink);

#if defined(HAVE_PTHREAD_GET_STACKSIZE_NP) || (defined(QORE_HAVE_PTHREAD_GETATTR_NP) && defined(HAVE_PTHREAD_ATTR_GETSTACKSIZE))
#define QORE_HAVE_GET_STACK_SIZE
#endif

#if defined(QORE_HAVE_PTHREAD_SETNAME_NP_1) || defined(QORE_HAVE_PTHREAD_SETNAME_NP_2) || defined(QORE_HAVE_PTHREAD_SETNAME_NP_3) || defined(QORE_HAVE_PTHREAD_SET_NAME_NP)
#if defined(HAVE_PTHREAD_GET_NAME_NP) || defined(HAVE_PTHREAD_GETNAME_NP)
#define QORE_HAVE_THREAD_NAME
#endif
#endif

//! Returns the size of the static thread-local storage that the C library places at the top of each thread's stack
/** glibc takes a thread's static TLS (and its guard page) from the stack size requested for the thread, so a thread
    created with a small stack has that much less stack for its code: with libqore's thread-local data, a 128KB
    thread had too little left to start running Qore code (the stack guard raised STACK-LIMIT-EXCEEDED at thread
    start).  Other C libraries (musl, macOS) allocate it separately, and 0 is returned.

    The size is taken from glibc's \c __pthread_get_minstack(), as other runtimes do (JVM, Rust); it is constant for
    the process, as dlopen() takes static TLS for modules from a surplus reserved at startup.
*/
DLLLOCAL size_t q_thread_stack_tls_size();

class QorePThreadAttr {
private:
    pthread_attr_t attr;
    //! the stack size requested with setstacksize(), without the static TLS added to it; 0 if not set
    size_t requested_stack_size = 0;

public:
    DLLLOCAL QorePThreadAttr() {
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE);
    }

    DLLLOCAL ~QorePThreadAttr() {
        //printd(2, "calling pthread_attr_destroy(%p)\n", &attr);
        pthread_attr_destroy(&attr);
        //printd(2, "returned from pthread_attr_destroy(%p)\n", &attr);
    }

#ifdef HAVE_PTHREAD_ATTR_GETSTACK
    DLLLOCAL void getstack(void*& ptr, size_t& ssize) {
        pthread_attr_getstack(&attr, &ptr, &ssize);
    }
#endif

    //! Returns the stack size of threads created with these attributes, as requested with setstacksize()
    DLLLOCAL size_t getstacksize() const {
        if (requested_stack_size) {
            return requested_stack_size;
        }
        size_t ssize;
        pthread_attr_getstacksize(&attr, &ssize);
        return ssize;
    }

    //! Sets the stack size of threads created with these attributes
    /** The stack of each thread is this size for its code: the static TLS that the C library places on the stack
        (see q_thread_stack_tls_size()) is added to it; a total below the platform's minimum (PTHREAD_STACK_MIN,
        ex: 128 KB on Linux aarch64) is raised to the minimum, so the thread gets at least the requested size
    */
    DLLLOCAL int setstacksize(size_t ssize) {
        size_t total = ssize + q_thread_stack_tls_size();
#ifdef PTHREAD_STACK_MIN
        if (total < static_cast<size_t>(PTHREAD_STACK_MIN)) {
            total = static_cast<size_t>(PTHREAD_STACK_MIN);
        }
#endif
        int rc = pthread_attr_setstacksize(&attr, total);
        if (!rc) {
            requested_stack_size = ssize;
        }
        return rc;
    }

    DLLLOCAL pthread_attr_t* get_ptr() {
        return &attr;
    }

#ifdef QORE_HAVE_GET_STACK_SIZE
    DLLLOCAL static size_t getCurrentThreadStackSize() {
#ifdef HAVE_PTHREAD_GET_STACKSIZE_NP
        return pthread_get_stacksize_np(pthread_self());
#else
        pthread_attr_t attr;
        if (pthread_getattr_np(pthread_self(), &attr)) {
            return 0;
        }
        ON_BLOCK_EXIT(pthread_attr_destroy, &attr);
        size_t size = 0;
        if (pthread_attr_getstacksize(&attr, &size)) {
            return 0;
        }
        return size;
#endif
    }

    //! Retrieves the current thread's true stack bounds
    /** @param base set to the lowest address of the usable stack (the true
        stack bottom for downward-growing stacks)
        @param size set to the usable stack size in bytes

        @return 0 on success, -1 if the bounds could not be determined

        This is used to anchor the stack-overflow guard limit to the real stack
        bottom rather than to the stack position captured when the thread's
        ThreadData is constructed: that position can be well below the true top
        when the thread runs significant native code first, which would
        otherwise silently shrink the QORE_STACK_GUARD margin.
    */
    DLLLOCAL static int getCurrentThreadStackBounds(size_t& base, size_t& size) {
        base = 0;
        size = 0;
#ifdef HAVE_PTHREAD_GET_STACKSIZE_NP
        // Darwin: pthread_get_stackaddr_np() returns the highest address (top);
        // it is always available alongside pthread_get_stacksize_np()
        size = pthread_get_stacksize_np(pthread_self());
        void* top = pthread_get_stackaddr_np(pthread_self());
        if (!size || !top) {
            size = 0;
            return -1;
        }
        base = reinterpret_cast<size_t>(top) - size;
        return 0;
#elif defined(HAVE_PTHREAD_ATTR_GETSTACK) && defined(QORE_HAVE_PTHREAD_GETATTR_NP)
        pthread_attr_t attr;
        if (pthread_getattr_np(pthread_self(), &attr)) {
            return -1;
        }
        ON_BLOCK_EXIT(pthread_attr_destroy, &attr);
        void* ptr = nullptr;
        size_t ssize = 0;
        // POSIX: pthread_attr_getstack() returns the lowest address of the stack
        if (pthread_attr_getstack(&attr, &ptr, &ssize) || !ptr || !ssize) {
            return -1;
        }
        base = reinterpret_cast<size_t>(ptr);
        size = ssize;
        return 0;
#else
        return -1;
#endif
    }
#endif
};

DLLLOCAL extern QorePThreadAttr& ta_default;

#ifdef QORE_MANAGE_STACK
DLLLOCAL int check_stack(ExceptionSink* xsink);
#endif

//! The stack limit of the current thread (ThreadData::stack_limit), or 0 if it has none or no thread data
/** Set with the limit (ThreadData::setStackLimit()), so that q_thread_stack_reserve_exceeded() is a TLS read and a
    comparison inline; atomic only because the primary thread's limit can be set by another thread
    (enforcePrimaryStackSize()), and constant-initialized, so that its reads need no TLS initialization guard.

    It has the default TLS model: an initial-exec variable marks the whole library STATIC_TLS, and glibc cannot then
    load libqore with dlopen() (as an embedding runtime such as Python or a JVM does), as its TLS is larger than the
    static TLS that glibc keeps in reserve for such libraries (see examples/test/qore/misc/libqore-dlopen)
*/
DLLLOCAL extern constinit thread_local std::atomic<size_t> q_thread_stack_limit_tls;

//! The number of times that the current thread has started user code: the body of a function, method, destructor or
//! closure, or the initializer of a member, a static variable or a default argument
/** A frame that caches top-level locals, which any user code can change, compares it where it reads a cached value with
    the number that it saw before, and reads the variable again if it is another (qore#9912).  Native code reads it
    through its address (qore_rt_user_code_runs())
*/
DLLLOCAL extern constinit thread_local uint64_t q_user_code_runs;

//! The parse stack reserve of the current thread (see qore_parse_stack_reserve())
/** Set from the stack that the thread can use when its data is bound (ThreadData::setStackReserves()), so that
    q_thread_parse_stack_reserve_exceeded() is two TLS reads and a comparison inline; atomic and constant-initialized
    for the reasons of q_thread_stack_limit_tls.  Its initial value is the largest reserve, for a thread whose data
    has not set it, which has no stack limit (q_thread_stack_limit_tls is 0)
*/
DLLLOCAL extern constinit thread_local std::atomic<size_t> q_thread_parse_stack_reserve_tls;

//! The IR lowering stack reserve of the current thread (see qore_ir_lowering_stack_reserve())
/** Set with q_thread_parse_stack_reserve_tls, for the same reasons; its initial value is the largest reserve
*/
DLLLOCAL extern constinit thread_local std::atomic<size_t> q_thread_ir_lowering_stack_reserve_tls;

//! Returns true if the current thread's stack is smaller than the default thread stack size
/** The default thread stack size is the size that new Qore threads are created with: STACK_SIZE unless
    set_default_thread_stack_size() changed it, read with q_thread_get_stack_size().  The stack size of the current
    thread is the one determined when its thread data was created (ThreadData::stack_size).  The primary thread is never
    smaller, whatever its size: its stack is the process's, which code that runs in it cannot choose.

    The total stack size is compared, not the stack that remains: a thread whose stack is at least the default size is
    assumed to have enough stack for a module, so that a module that exceeds it (\c STACK-LIMIT-EXCEEDED) is assumed
    to have a bug, while in a smaller thread, the error depends on the thread (see qore_find_thread_stack_error())
*/
DLLLOCAL bool q_thread_stack_smaller_than_default();

//! Returns true if less than the given number of bytes remain above the current thread's stack limit
/** For native code that recurses without an exception sink to report check_stack()'s exception, such as IR
    lowering and parse initialization: it stops before the next recursion step could exhaust the stack.  Always false
    for a thread with no stack limit, and where the stack is not managed.

    @param reserve the stack, in bytes, that the caller needs before it reaches its next check
*/
DLLLOCAL inline bool q_thread_stack_reserve_exceeded(size_t reserve) {
#ifdef QORE_MANAGE_STACK
    size_t limit = q_thread_stack_limit_tls.load(std::memory_order_relaxed);
    // a thread with no stack guard has no limit (see QTF_NO_STACK_GUARD)
    if (!limit) {
        return false;
    }
    size_t pos = get_stack_pos();
#ifdef STACK_DIRECTION_DOWN
    return pos < limit + reserve;
#else
    return pos + reserve > limit;
#endif
#else
    return false;
#endif
}

//! Returns true if less than the current thread's parse stack reserve remains above its stack limit
/** For parse initialization, module loads and the walks of the code made while it is parsed: they stop with the
    parse error QORE_PARSE_STACK_ERR while the reserve remains.  The reserve depends on the stack size of the thread
    (see qore_parse_stack_reserve()).  Always false for a thread with no stack limit, and where the stack is not
    managed.
*/
DLLLOCAL inline bool q_thread_parse_stack_reserve_exceeded() {
#ifdef QORE_MANAGE_STACK
    return q_thread_stack_reserve_exceeded(q_thread_parse_stack_reserve_tls.load(std::memory_order_relaxed));
#else
    return false;
#endif
}

//! Returns true if less than the current thread's IR lowering stack reserve remains above its stack limit
/** For IR lowering and the walks of the code that it and IR optimization make: they stop while the reserve remains,
    and the code runs on the AST tier (see QoreIRLowering::stackLimitReached()).  The reserve depends on the stack size
    of the thread (see qore_ir_lowering_stack_reserve()).  Always false for a thread with no stack limit, and where the
    stack is not managed.
*/
DLLLOCAL inline bool q_thread_ir_lowering_stack_reserve_exceeded() {
#ifdef QORE_MANAGE_STACK
    return q_thread_stack_reserve_exceeded(q_thread_ir_lowering_stack_reserve_tls.load(std::memory_order_relaxed));
#else
    return false;
#endif
}

//! Returns the stack that IR lowering can use in the current thread before it reaches the thread's reserve
/** The stack above the thread's stack limit and its IR lowering stack reserve (see
    q_thread_ir_lowering_stack_reserve_exceeded()), 0 if the reserve is reached, and SIZE_MAX for a thread with no
    stack limit and where the stack is not managed.  A lowering that stopped for lack of stack is made again only by a
    call that has more of it (see UserVariantBase::attemptIRLowering())
*/
DLLLOCAL inline size_t q_thread_ir_lowering_stack_budget() {
#ifdef QORE_MANAGE_STACK
    size_t limit = q_thread_stack_limit_tls.load(std::memory_order_relaxed);
    if (!limit) {
        return SIZE_MAX;
    }
    size_t reserve = q_thread_ir_lowering_stack_reserve_tls.load(std::memory_order_relaxed);
    size_t pos = get_stack_pos();
#ifdef STACK_DIRECTION_DOWN
    return pos > limit + reserve ? pos - (limit + reserve) : 0;
#else
    return limit > pos + reserve ? limit - (pos + reserve) : 0;
#endif
#else
    return SIZE_MAX;
#endif
}

//! @defgroup destructor_stack_floor Destructors at the stack limit (qore#6861)
/** A destructor can run with too little stack left for it: that of an object released in the frames that unwind from
    a STACK-LIMIT-EXCEEDED exception, for example.  Its stack check would fail, and the destructor would not run, so
    that a file, lock or connection that it closes would stay open.

    When a stack check fails while a destructor runs (RObject::DestructorRunHelper), the limit is moved down by
    QORE_DESTRUCTOR_STACK_SLICE bytes (the floor) and the check is made again: the destructor, every call that it makes
    and the destructors of the objects that it releases check the stack against the floor, until the destructor that
    was running when the floor was set returns, which restores the limit.  A destructor that recurses without end
    raises STACK-LIMIT-EXCEEDED at the floor, and once the slice is used up, a destructor fails as it did without it.
    The rest of the guard, below the floor, remains for raising the exception and the native frames of the functions
    called.  Nothing is done until a check fails.  The call of a builtin destructor makes no check of its own, at any
    limit, see @ref QCEF_BUILTIN_DESTRUCTOR.

    In a call into a sandbox with a stack size limit, the limit is moved in the same way, for the objects of the
    sandboxed code and of trusted code alike, so that a lock that a destructor releases is not kept.  What the sandboxed
    code can use beyond its limit is bounded:
    - the floor is set once in a thread at a time: a destructor that runs in another one shares its floor, so that
      destructors that call each other end at a fixed depth.  When the first one has returned, the next one can have the
      slice, from the same limit: the depth is the same, and all other limits of the sandbox (wall time, CPU time,
      memory) hold as before
    - only a destructor that was called in the innermost call into a sandbox, or that is this call (that of an object
      that the code of a sandbox created), gets it, not the code of a sandbox that a destructor calls.  A call
      that a destructor of trusted code makes back into the sandbox that the thread is in belongs to the same entry, so
      it can use the slice of that destructor
    - the floor is never beyond the limit of another call into a sandbox, nor more than QORE_DESTRUCTOR_STACK_SLICE
      bytes beyond the thread's own limit, as that of the sandbox is never beyond it.  In an exit block that has
      QORE_EXIT_BLOCK_STACK_STEP it is counted from the end of the step, as without a sandbox: at most both together
    - there is none where an exit block has no step (see QoreSandboxBudgetStack::getExitBlockStepLimit()), where a
      sandbox's stack is closed, or where the entry into the Program was refused for its isolation
*/
//@{
//! Returns the number of destructors running in this thread; see RObject::DestructorRunHelper
DLLLOCAL unsigned q_object_destructor_depth();

//! Returns the number of destructors running when the floor was set in this thread, or 0 if it is not set
DLLLOCAL unsigned q_destructor_floor_depth();

//! Sets the number of destructors running when the floor was set in this thread (0: not set)
DLLLOCAL void q_set_destructor_floor_depth(unsigned depth);

//! Restores the stack limit that the floor replaced; called when the destructor that set it returns
DLLLOCAL void q_destructor_stack_floor_leave();
//@}

//! @defgroup exit_block_stack Exit blocks at the stack limit
/** The code of an exit block (on_exit, on_success, on_error) releases what the code before it took, so it must be able
    to run whenever its block is left, also when the stack is used up:
    - registering an exit block requires QORE_EXIT_BLOCK_STACK_RESERVE bytes of stack (a quarter of a stack or of a
      sandbox's limit smaller than four times that, but never less than QORE_EXIT_BLOCK_STACK_STEP).  If they are not
      left, the block is registered and STACK-LIMIT-EXCEEDED is raised there, before the code after it runs.  An exit
      block runs in the frame that registered it, so a block whose registration required the reserve has it at a normal
      exit too.  Of exit blocks that follow each other only one requires it
      (StatementBlock::chooseExitBlockStackChecks()), so that what they release together is released when it fails, as
      in "on_success commit(); on_error rollback();"
    - a function that an exit block calls needs only the step, so that the rest of an exit block's work is done with the
      stack that was required for it: the block runs with at least the reserve at a normal exit.  The same applies to
      a destructor on its slice of the stack guard, see @ref destructor_stack_floor
    - an exit block in the body of another one, at any depth of its statements, runs in the frame of that one and
      requires no stack of its own
    - a block that starts with less than the step because of STACK-LIMIT-EXCEEDED gets the step from the stack guard,
      once: the blocks nested in it get no other
    - code in exit blocks that exceeds the limit again and again (a function that calls itself in its exit block) would
      double at each level: after QORE_EXIT_BLOCK_STACK_FAILURES failures within an outermost block, each further block
      can use the reserve below its own start, and after twice as many the step only.  With the step, no function that
      a block calls can register an exit block, so an outermost block keeps the reserve, until it has exceeded the limit
      with all of it: the same block gets the step at the levels after that.  At most QORE_EXIT_BLOCK_STACK_REPEATED
      blocks are told apart; then each block that is not one of them gets the step too, which bounds the cost for any
      number of functions that call each other
    - each level of such a function runs an outermost block in its turn, which could go down to the end of the stack
      again: the count of an outermost block starts with a part (QORE_EXIT_BLOCK_STACK_UNWIND_SHARE) of the failures
      that the exception being raised has collected already, so that the cost is not the square of the stack size.
      A block that needs much stack fails a few times near the end of the stack only, and is not affected, unless
      exit blocks have failed a thousand times before it

    In a call into a sandbox with a stack size limit the step goes beyond the one limit in force, the thread's own or
    that of the innermost such call, and never beyond that of another call; it is not given where another call's limit
    is in force, nor beyond a sandbox's limit in a trusted build or a module's init closure, nor where a sandbox's
    stack is closed (see QoreSandboxBudgetStack::getExitBlockStepLimit()).
*/
//@{
//! The stack that registering an exit block requires
#define QORE_EXIT_BLOCK_STACK_RESERVE (32 * 1024)

//! The stack that an exit block that runs because of the stack limit can use in any case
/** A block that calls a function that releases a lock and calls another function, which formats a log message, must run
    to its end at every offset.  The smallest sizes with which it does, measured in steps of 2 KB in a debug build,
    whose frames are the largest: x86_64 IR 18 KB, JIT 14 KB, AST at most 12 KB; aarch64 IR 16 KB, JIT 14 KB, AST 8 KB.
    With 24 KB or more on x86_64, QORE_EXIT_BLOCK_STACK_RESERVE is too small for a block that calls a function with an
    exit block.  With the slice of a destructor (QORE_DESTRUCTOR_STACK_SLICE) it leaves 28 KB of the stack guard to
    native code
*/
#define QORE_EXIT_BLOCK_STACK_STEP (20 * 1024)

static_assert(QORE_EXIT_BLOCK_STACK_STEP < QORE_EXIT_BLOCK_STACK_RESERVE);

//! The number of times that the limit can be exceeded within an outermost exit block before its nested blocks get less
#define QORE_EXIT_BLOCK_STACK_FAILURES 100

//! The number of outermost exit blocks that can exceed the limit with the whole reserve before each other gets less
#define QORE_EXIT_BLOCK_STACK_REPEATED 16

//! The number of exceptions up to which the chain of a block keeps those of the stack limit in its exit blocks
/** See qore_exit_block_merge().  With the exception that gives the number of the others, a program gets them all from
    the exception hash (QORE_MAX_EXCEPTIONS), and the default report shows them (its limit is 10)
*/
#define QORE_EXIT_BLOCK_STACK_KEPT 8

//! An outermost exit block counts one in this number of the failures since the stack limit was exceeded first
#define QORE_EXIT_BLOCK_STACK_UNWIND_SHARE 10

//! Checks the stack for an exit block that was just registered; returns 0, or -1 with STACK-LIMIT-EXCEEDED raised
DLLLOCAL int qore_exit_block_check_stack(ExceptionSink* xsink);

//! Returns the last entry of the call stack that the exception being raised keeps, or nullptr for all of them
/** The entry that was current when the innermost exit block that runs because of the stack limit started, for an
    exception of the stack limit raised in it
*/
DLLLOCAL const QoreStackLocation* qore_exit_block_call_stack_end();

//! Returns true if the cleanup of trusted code runs on the current thread
/** The destructor of a trusted class, or an exit block of trusted code in a call of a sandbox: it goes on for
    QORE_SANDBOX_CLEANUP_TIME_US after a time limit of the call has run out, and with QORE_SANDBOX_CLEANUP_BYTES more
    after a memory limit (see "Cleanup after a limit" in design/sandbox-resource-limits.md)
*/
DLLLOCAL bool qore_thread_in_cleanup();

//! Returns true if the cleanup that runs on the current thread is that of code that the sandbox governs
/** Only while qore_thread_in_cleanup() is true.  The code of a sandbox that trusts it (see
    SandboxManager::setUncontrolledApiPolicy()) is trusted code as well, but after a time limit of its own sandbox it has
    one second budget (qore#9788), and not the time for the cleanups of the code that called or serves the sandbox.
    What it calls in its cleanup belongs to that cleanup, also a function of the host, unless a destructor or an exit
    block of the host runs there

    @param sm the sandbox of a budget
*/
DLLLOCAL bool qore_cleanup_is_governed(const QoreSandboxManager* sm);

//! Returns true if an exit block of trusted code runs on the current thread in a call of a sandbox
/** It goes on for the same time after an interrupt of the sandbox; a trusted destructor is not ended by one at all
*/
DLLLOCAL bool qore_thread_in_exit_block_cleanup();

//! Marks an exit block that starts on the current thread as the cleanup of trusted code
/** @return true if marked: the thread is in a call of a sandbox, and the code of the block is not restricted; the
    caller then calls qore_exit_block_cleanup_end() when the block has ended, in whatever way
*/
DLLLOCAL bool qore_exit_block_cleanup_begin_intern();

//! documented in QoreClassIntern.h
DLLLOCAL extern std::atomic<bool> qore_sandbox_seen_flag;

//! As qore_exit_block_cleanup_begin_intern(), with one load for a process that has never seen a sandbox
/** There is no limit then that a mark could postpone, and the thread is in no call of a sandbox (see
    qore_sandbox_seen()).  A sandbox that code enters while the block runs changes nothing for the block, which began
    outside of its calls: it is not marked either if the process has seen a sandbox before
*/
static inline bool qore_exit_block_cleanup_begin() {
    return __builtin_expect(qore_sandbox_seen_flag.load(std::memory_order_acquire), 0)
        && qore_exit_block_cleanup_begin_intern();
}

//! Ends the marks of \a count exit blocks (see qore_exit_block_cleanup_begin())
DLLLOCAL void qore_exit_block_cleanup_end(unsigned count = 1);

//! The number of exit blocks running on the thread that a @ref QoreExitBlockRunning counts
/** Those that native code runs as part of its function are counted by its list of exit blocks instead (see
    qore_native_exit_blocks_running())
*/
extern DLLLOCAL constinit thread_local unsigned q_exit_blocks_running;

//! Counts an exit block as running on the thread, from start() to end() or its destruction
class QoreExitBlockRunning {
public:
    DLLLOCAL QoreExitBlockRunning() = default;

    DLLLOCAL QoreExitBlockRunning(QoreExitBlockRunning&& old) noexcept : counted(old.counted), cleanup(old.cleanup) {
        old.counted = false;
        old.cleanup = false;
    }

    DLLLOCAL ~QoreExitBlockRunning() {
        end();
    }

    QoreExitBlockRunning(const QoreExitBlockRunning&) = delete;
    QoreExitBlockRunning& operator=(const QoreExitBlockRunning&) = delete;

    //! Starts the count, if it has not been started
    DLLLOCAL void start() {
        if (!counted) {
            counted = true;
            ++q_exit_blocks_running;
            cleanup = qore_exit_block_cleanup_begin();
        }
    }

    //! Ends the count, if it has been started
    DLLLOCAL void end() {
        if (counted) {
            counted = false;
            assert(q_exit_blocks_running);
            --q_exit_blocks_running;
            if (cleanup) {
                cleanup = false;
                qore_exit_block_cleanup_end();
            }
        }
    }

private:
    bool counted = false;
    //! true if the block is marked as the cleanup of trusted code (see qore_exit_block_cleanup_begin())
    bool cleanup = false;
};

//! Counts an exit block as running, and sets the stack limit for its run while an exception is pending
class QoreExitBlockStackHelper {
public:
    /** @param pending the sink with the exception that leaves the block, or nullptr
        @param code identifies the exit block: its source block, the same for each run of it by the AST, the IR
        interpreter and the JIT, or its function in a precompiled module or executable; never read.  nullptr for code
        of the runtime that must run when a call ends and is no exit block (a Program's exit handler): it gets the
        step too, but earlier failures do not limit it if no exit block is running around it, as it does not call
        itself through its own runs
    */
    DLLLOCAL QoreExitBlockStackHelper(const ExceptionSink* pending, const void* code) {
        running.start();
        if (pending && pending->isException()) {
            enter(*pending, code);
        }
    }

    DLLLOCAL ~QoreExitBlockStackHelper() {
        if (active) {
            leave();
        }
    }

    QoreExitBlockStackHelper(const QoreExitBlockStackHelper&) = delete;
    QoreExitBlockStackHelper& operator=(const QoreExitBlockStackHelper&) = delete;

    //! Returns the last entry of the call stack that an exception of the stack limit raised in the block keeps
    DLLLOCAL const QoreStackLocation* getLocation() const {
        return location;
    }

    //! Returns the stack limit that was in force before this block and those around it replaced it
    /** @param current the stack limit in force
    */
    DLLLOCAL size_t getReplacedLimit(size_t current) const {
        for (const QoreExitBlockStackHelper* h = this; h; h = h->outer) {
            if (h->limit == current) {
                current = h->saved_limit;
            }
        }
        return current;
    }

private:
    size_t saved_limit = 0;
    size_t limit = 0;
    //! the location that was current when the block started
    const QoreStackLocation* location = nullptr;
    //! the block that ran because of the stack limit when this one started, if any
    const QoreExitBlockStackHelper* outer = nullptr;
    bool active = false;
    bool stepped = false;
    bool floor_set = false;
    QoreExitBlockRunning running;

    //! Out of line: an exit block that runs without an exception pays only for the test
    DLLLOCAL void enter(const ExceptionSink& pending, const void* code);
    DLLLOCAL void leave();
};

//! Moves the exceptions that an exit block raised to the sink of its block
/** The exceptions of the exit block that the stack limit raised and that would make the chain longer than
    QORE_EXIT_BLOCK_STACK_KEPT exceptions are dropped, and one more exception, the last of the merged chain, gives
    their number
*/
DLLLOCAL void qore_exit_block_merge(ExceptionSink& xsink, ExceptionSink& block_xsink);
//@}

//! sets the code being parsed: its name, its return type and, for the code of a method variant, the variant
class ParseCodeInfoHelper {
private:
    const char* parse_code;
    const QoreTypeInfo* returnTypeInfo;
    const AbstractQoreFunctionVariant* variant;

public:
    DLLLOCAL ParseCodeInfoHelper(const char* n_parse_code, const QoreTypeInfo* n_returnTypeInfo,
            const AbstractQoreFunctionVariant* n_variant = nullptr) {
        parseSetCodeInfo(n_parse_code, n_returnTypeInfo, n_variant, parse_code, returnTypeInfo, variant);
    }

    DLLLOCAL ~ParseCodeInfoHelper() {
        parseRestoreCodeInfo(parse_code, returnTypeInfo, variant);
    }
};

class NamespaceParseContextHelper {
private:
    qore_ns_private* ns;
    bool restore;

public:
    DLLLOCAL NamespaceParseContextHelper(qore_ns_private* n_ns) {
        thread_set_ns(n_ns, ns);
        restore = (ns != n_ns);
    }

    DLLLOCAL ~NamespaceParseContextHelper() {
        if (restore) {
            thread_set_ns(ns);
        }
    }
};

class OptionalNamespaceParseContextHelper {
private:
    qore_ns_private* ns;
    bool restore;

public:
    DLLLOCAL OptionalNamespaceParseContextHelper(qore_ns_private* n_ns) {
        if (n_ns) {
            thread_set_ns(n_ns, ns);
            restore = (ns != n_ns);
        } else {
            restore = false;
        }
    }

    DLLLOCAL ~OptionalNamespaceParseContextHelper() {
        if (restore) {
            thread_set_ns(ns);
        }
    }
};

class QoreParseClassHelper {
protected:
    const qore_class_private* cls;
    qore_ns_private* ns;
    bool restore;

public:
    DLLLOCAL QoreParseClassHelper(QoreClass* new_cls, qore_ns_private* new_ns = nullptr);

    DLLLOCAL ~QoreParseClassHelper();
};

class ThreadData;

class ThreadProgramData : public QoreReferenceCounter {
private:
   // for the set of QoreProgram objects we have local variables in
   typedef std::set<QoreProgram*> pgm_set_t;
   pgm_set_t pgm_set;

   //! the thread's thread-local data in each Program family it has data in, by family root
   /** The key nullptr holds the data used after a family's thread-local data has been freed for the last time, which
       is a bug that debug builds assert on; see the thread-local data comment in qore_program_private_base
   */
   typedef std::map<qore_program_private*, QoreHashNode*> tld_map_t;
   tld_map_t tld_map;

   // lock for pgm_set and tld_map (which are accessed from multiple threads when QorePrograms deregister themselves
   // or free the thread-local data of their family)
   QoreThreadLock pslock;

   ThreadData* td;
   //! the thread's TID, kept here: a Program reads it from its records of a thread that can have ended, whose
   //! ThreadData has been freed (see qore_program_private::clearProgramThreadData())
   const int tid;
   //! true if the thread is a foreign thread, kept here for the same reason: the debugger reads it from a Program's
   //! records of its threads (canRunDebugCallbacks()), also of a thread that has ended (qore#7103)
   const bool foreign;

   //! a cached local data of the thread in a Program with module lifetime; see findModuleProgramData()
   struct ModuleProgramDataCacheEntry {
      const QoreProgram* pgm = nullptr;
      ThreadLocalProgramData* tlpd = nullptr;
   };
   static constexpr unsigned ModuleProgramDataCacheSize = 8;
   //! accessed by the thread itself only
   ModuleProgramDataCacheEntry module_pgm_cache[ModuleProgramDataCacheSize];
   unsigned module_pgm_cache_next = 0;
   //! set when the thread's data is deleted (del()), after which the cache is neither used nor filled
   bool module_pgm_cache_disabled = false;

public:
   //! initializes the lock again in a child process created with fork(), where the thread does not exist
   DLLLOCAL void reinitLockAfterFork() {
      pslock.reinitAfterFork();
   }

private:

   DLLLOCAL ~ThreadProgramData() {
      assert(pgm_set.empty());
      assert(tld_map.empty());
#ifdef DEBUG
      dbgUnregister(dbg_id);
#endif
   }

public:
   DLLLOCAL ThreadProgramData(ThreadData* n_td, int n_tid, bool n_foreign) : td(n_td), tid(n_tid),
         foreign(n_foreign) {
#ifdef DEBUG
      dbg_id = dbgRegister();
#endif
   }

   DLLLOCAL void ref() {
      ROreference();
   }

   //! Returns the thread's thread-local data in the family of the given root with a reference for the caller
   /** Must be called in the thread itself.

       @param root the root of the family
       @param create if true, the hash is created and the thread registered with the root if the thread has no data
       in the family
       @param final set to true if \a create is true and the family's thread-local data has been freed for the last
       time; nullptr is returned then
       @param ref if false, no reference is added for the caller: the hash is valid until the thread ends or the
       family's root frees the family's data; see QoreProgram::getThreadData()

       @return the hash with a reference for the caller (unless \a ref is false), or nullptr
   */
   DLLLOCAL QoreHashNode* getThreadDataRef(qore_program_private* root, bool create, bool& final, bool ref = true);

   //! Returns the hash used after a family's thread-local data has been freed for the last time
   /** @param ref if true, a reference is added for the caller
   */
   DLLLOCAL QoreHashNode* getOrphanThreadDataRef(bool ref = true);

   //! Removes the thread's thread-local data in the family of the given root and returns it with its reference
   /** Called by the root while freeing the family's data; the root has already removed the thread from its registry.
   */
   DLLLOCAL QoreHashNode* detachThreadData(qore_program_private* root);

   //! Frees all the thread's thread-local data; dereferences the hashes outside all locks, until none is left
   DLLLOCAL void freeAllThreadData(ExceptionSink* xsink);

   DLLLOCAL void delProgram(QoreProgram* pgm);

   //! returns the thread's local data of a Program with module lifetime cached by cacheModuleProgramData(), or nullptr
   /** Only for an entry into the Program without its thread count (see qore_stop_module_uncounted_entries()): the
       Program is not torn down while such entries are allowed, so the thread's local data in it stays in place until
       the thread's data is deleted (del(), which disables the cache: at the end of the thread, and for the signal
       thread after each signal handler).  Called in the thread itself only
   */
   DLLLOCAL ThreadLocalProgramData* findModuleProgramData(const QoreProgram* pgm) const {
      // the entry cached last first: a thread usually calls into one module at a time
      unsigned i = (module_pgm_cache_next + ModuleProgramDataCacheSize - 1) % ModuleProgramDataCacheSize;
      for (unsigned n = 0; n < ModuleProgramDataCacheSize; ++n) {
         const ModuleProgramDataCacheEntry& e = module_pgm_cache[i];
         if (e.pgm == pgm) {
            return e.tlpd;
         }
         i = i ? i - 1 : ModuleProgramDataCacheSize - 1;
      }
      return nullptr;
   }

   //! forgets the cached local data of the thread in the given Program, which is deleted; called in the thread itself
   DLLLOCAL void forgetModuleProgramData(const QoreProgram* pgm) {
      for (ModuleProgramDataCacheEntry& e : module_pgm_cache) {
         if (e.pgm == pgm) {
            e = ModuleProgramDataCacheEntry();
         }
      }
   }

   //! returns true if the cache of the thread's local data of Programs with module lifetime is used
   DLLLOCAL bool moduleProgramDataCacheEnabled() const {
      return !module_pgm_cache_disabled;
   }

   //! uses the data again after del() freed it, for a thread that runs more code after that (qore#7025)
   /** The signal thread frees the data of each handler with del() and then runs the next handler with the same data:
       the cache that del() disabled for the destructors that it runs, and emptied, is used again.  The thread can be
       in a Program's set again (pgm_set): the last freeAllThreadData() of del() runs after the Programs were left,
       and a destructor that it runs can enter one, whose data is then the thread's for the next handler
   */
   DLLLOCAL void reuseAfterDel() {
      module_pgm_cache_disabled = false;
   }

   //! caches the thread's local data of a Program with module lifetime; see findModuleProgramData()
   DLLLOCAL void cacheModuleProgramData(const QoreProgram* pgm, ThreadLocalProgramData* tlpd) {
      if (module_pgm_cache_disabled) {
         return;
      }
      module_pgm_cache[module_pgm_cache_next] = {pgm, tlpd};
      module_pgm_cache_next = (module_pgm_cache_next + 1) % ModuleProgramDataCacheSize;
   }

   //! saves the thread's data for the current Program and sets the thread's local Program data
   /** @param runtime true to instantiate the Program's top-level local variables for the thread

       @return true if this is the thread's first entry into the Program; the caller then runs the Program's thread
       initialization code (qore_program_private::doThreadInit()), after the Program's thread entry handler
   */
   DLLLOCAL bool saveProgram(bool runtime, bool* first_entry = nullptr);
   DLLLOCAL void del(ExceptionSink* xsink);

#ifdef DEBUG
   //! returns true if del() has nothing to release
   DLLLOCAL bool empty() {
      AutoLocker al(pslock);
      return pgm_set.empty() && tld_map.empty();
   }
#endif
   DLLLOCAL bool canRunDebugCallbacks() const;

   //! Returns true if the thread has thread-local data in a Program family
   DLLLOCAL bool hasThreadData();

   //! Clears the thread's thread-local data in all Program families without unregistering the thread
   /** Clears the thread-local hash (tld) of each Program family this thread has data in.  Unlike del(), this does
       not remove the thread from programs or destroy the ThreadProgramData — the thread continues to be available
       for new tasks.  The hashes are cleared outside all locks, as clearing them can run destructors.
   */
   DLLLOCAL void clearAllProgramThreadData(ExceptionSink* xsink);

   DLLLOCAL void deref() {
      if (ROdereference())
         delete this;
   }
   DLLLOCAL int gettid();

#ifdef DEBUG
   //! debug-only hook run by del() for each Program after it leaves the set and before its reference is released
   /** Called with the thread's TID and the Program.  Tests use it to drop a Program's last reference from
       another thread at exactly the point where this thread holds the last dependency reference.
   */
   typedef void (*dbg_after_unlist_t)(int tid, QoreProgram* pgm);
   DLLLOCAL static std::atomic<dbg_after_unlist_t> dbg_after_unlist;

   //! debug-only: returns the ID of this object, unique in the process (also over objects that were destroyed)
   DLLLOCAL int64 dbgGetId() const {
      return dbg_id;
   }

   //! debug-only: waits until the object with the given ID has been destroyed; returns false on timeout
   /** A test follows the data of the threads it started without counting the objects of the other threads of the
       process
   */
   DLLLOCAL static bool dbgWaitReleased(int64 id, int64 timeout_ms);

private:
   //! debug-only: the ID of this object; see dbgGetId()
   int64 dbg_id;

   //! debug-only: registers a new object as live and returns its ID
   DLLLOCAL static int64 dbgRegister();

   //! debug-only: registers the object with the given ID as destroyed
   DLLLOCAL static void dbgUnregister(int64 id);
#endif
};

class ThreadFrameBoundaryHelper {
public:
    DLLLOCAL ThreadFrameBoundaryHelper(bool doit) : doit(doit) {
        if (doit) {
            //printd(5, "ThreadFrameBoundaryHelper::ThreadFrameBoundaryHelper: this:%p\n", this);
            thread_push_frame_boundary();
        }
    }

    DLLLOCAL ~ThreadFrameBoundaryHelper() {
        if (doit) {
            //printd(5, "ThreadFrameBoundaryHelper::~ThreadFrameBoundaryHelper: this:%p\n", this);
            thread_pop_frame_boundary();
        }
    }

private:
    bool doit;
};

//! Marks the frame that the default values of a closure's parameters are evaluated in, for as long as it exists
/** The closure's call has no entry on the thread's call stack yet when they are evaluated.  The only reader is the match
    of the frames with the entries for get_local_vars() and set_local_var_value()
    (ProgramThreadCountContextHelper::checkFramelessCalls()), which counts the frame by this mark.

    Made after the frame (ThreadFrameBoundaryHelper), and destroyed before it, by the same thread
*/
class ClosureDefaultFrameMark {
public:
    DLLLOCAL ClosureDefaultFrameMark() noexcept;
    DLLLOCAL ~ClosureDefaultFrameMark();

    ClosureDefaultFrameMark(const ClosureDefaultFrameMark&) = delete;
    ClosureDefaultFrameMark& operator=(const ClosureDefaultFrameMark&) = delete;

    //! Returns the mark of the given frame, starting with \a mark, or nullptr if it has none
    /** @param mark the thread's newest mark, if any
        @param tlpd the thread's data in the Program of the frame
        @param frame the number of the frame on the stack of local variables in \a tlpd
    */
    DLLLOCAL static const ClosureDefaultFrameMark* find(const ClosureDefaultFrameMark* mark,
            const ThreadLocalProgramData* tlpd, int frame) noexcept {
        while (mark && (mark->tlpd != tlpd || mark->frame != frame)) {
            mark = mark->prev;
        }
        return mark;
    }

    //! Returns the location where the code runs that calls the closure
    DLLLOCAL const QoreProgramLocation* getCallerLocation() const noexcept {
        return caller_loc;
    }

    //! Returns the newest entry on the thread's call stack when the frame was made; only to be compared
    /** The entries of the calls that the default values make are newer: the frame comes after them in a walk
    */
    DLLLOCAL const QoreStackLocation* getCallerEntry() const noexcept {
        return caller_entry;
    }

private:
    const ClosureDefaultFrameMark* prev;
    const ThreadLocalProgramData* tlpd;
    const QoreProgramLocation* caller_loc;
    const QoreStackLocation* caller_entry;
    int frame;
};

//! The frame of a call of a function or a method (not of a closure) made by a fast call path
/** As ThreadFrameBoundaryHelper, and the captured variables of a closure that makes the call are not in effect in the
    frame: the callee has its own locals.  A method that a closure created in the same method calls again would
    otherwise find its captured local there and use the variable of the call that created the closure instead of
    instantiating its own (see qore_rt_instantiate_local(), qore#9887).
*/
class ThreadCallFrameHelper {
public:
    DLLLOCAL ThreadCallFrameHelper() : old_closure_env(thread_enter_call_frame()) {
    }

    DLLLOCAL ~ThreadCallFrameHelper() {
        thread_leave_call_frame(old_closure_env);
    }

    ThreadCallFrameHelper(const ThreadCallFrameHelper&) = delete;
    ThreadCallFrameHelper& operator=(const ThreadCallFrameHelper&) = delete;

private:
    const QoreClosureBase* old_closure_env;
};

//! the attributes of a recursive lock (PTHREAD_MUTEX_RECURSIVE); use qore_recursive_mutex_attr() where the library
//! may not be initialized yet
DLLLOCAL extern pthread_mutexattr_t ma_recursive;

//! returns ma_recursive, initialized on first use
/** Valid while static objects are initialized, before qore_init() and after qore_cleanup(), where ma_recursive has
    not been initialized by init_qore_threads(): a recursive lock created then, and the child handler of a recursive
    lock in a process created with fork() then, would otherwise initialize the lock with uninitialized attributes
    (refused with EINVAL on macOS; a lock that is not recursive with glibc)
*/
DLLLOCAL const pthread_mutexattr_t* qore_recursive_mutex_attr();

//! the count that the current thread adds to thread_counter (its own run, or the ThreadPool task it runs)
/** A child process created with fork() by the thread keeps only this count; see QoreForkHandlers.h
*/
DLLLOCAL extern thread_local constinit int qore_thread_counter_share;

//! The bound, in milliseconds, of the waits of the end of the process for threads that do not end: exit() for the
//! threads that are ending (qore_exit_process()), and the deletion of the Program of the script for the foreign threads
//! that run in it (QoreProgramHelper, qore#6904)
static constexpr int64 QORE_PROCESS_END_WAIT_MS = 10 * 1000;

//! Returns the bound of the wait of the deletion of the Program of the script for the foreign threads that run in it
/** QORE_PROCESS_END_WAIT_MS unless the tests changed it (dbg_set_process_end_foreign_wait())
*/
DLLLOCAL int64 qore_process_end_foreign_wait_ms();

//! Sets the bound of qore_process_end_foreign_wait_ms(); for the tests (dbg_set_process_end_foreign_wait())
DLLLOCAL void qore_set_process_end_foreign_wait_ms(int64 ms);
//! the count that the current thread adds to tp_thread_counter (an external-lifecycle thread until it is joined)
DLLLOCAL extern thread_local constinit int qore_tp_thread_counter_share;

#ifdef DEBUG
//! called by QoreThreadList::cancelThread() before it publishes a claimed cancellation request, if set; tests use it
//! to publish after the thread has ended (dbg_cancel_thread_after_end())
DLLLOCAL extern thread_local constinit std::function<void()>* qore_dbg_cancel_before_publish;
#endif

#ifdef DEBUG
//! Test hook: starts a foreign thread that registers (with a reserved TID if \a reserved), sets its name (where the
//! platform has thread names) and ends without deregistering, which leaves its entry active (qore#8714)
/** @param reuse_ids if true, the IDs saved in the entry of the thread that has ended are then given to the calling
    thread, as when the system gives them to a new thread (QoreThreadList::dbgReuseThreadIds())
    @param watched set to true if the end of the thread was watched while it ran

    @return the TID of the thread, or -1 if it could not be started or could not register

    @note the entry of the thread is never released: the thread ended without deregistering
*/
DLLLOCAL int qore_dbg_foreign_thread_end_unregistered(const char* name, bool reserved, bool reuse_ids,
        bool& watched);
//! Test hook: true if the thread with the TID is active and its end is watched (qore#8714)
DLLLOCAL bool qore_dbg_thread_end_watched(int tid);
#endif

#ifdef QORE_HAVE_THREAD_NAME
DLLLOCAL void q_set_thread_name(const char* name);
DLLLOCAL void q_get_thread_name(QoreString& str);
//! Gets the name of the active thread with the given ID; returns -1 if there is no such thread
DLLLOCAL int q_get_thread_name(int tid, QoreString& str);
#if defined(__linux__) && defined(DEBUG)
//! Test hook: reads the name of a thread; while the descriptor of the read of another thread's name is open, runs a
//! child with the arguments given and reads its standard output and error (qore#8692)
/** @param fd set to the descriptor of the read, or -1 if no descriptor was opened (the calling thread's own name)
    @param cloexec set to true if that descriptor is close-on-exec
    @param out set to the output of the child, or the error of its start

    @return as q_get_thread_name(int, QoreString&)
*/
DLLLOCAL int qore_dbg_thread_name_query_child(int tid, const char* const* argv, QoreString& name, int& fd,
        bool& cloexec, std::string& out);
#endif
//! as q_get_thread_name(), for a thread that the calling code may see (qore#6750)
DLLLOCAL int q_get_visible_thread_name(int tid, QoreString& str, const QoreThreadVisibility& vis);
#ifdef DEBUG
//! Test hook: sets code that the thread functions that act on a TID run once, between the decision of the calling
//! code's view and the action (qore#6750); nullptr clears it
DLLLOCAL void qore_dbg_set_thread_visibility_hook(const ResolvedCallReferenceNode* code);
//! Runs and clears the code of qore_dbg_set_thread_visibility_hook(), if any; returns -1 if it raised an exception
DLLLOCAL int qore_dbg_run_thread_visibility_hook(ExceptionSink* xsink);
#endif
//! as qore_cancel_thread(), for a thread that the calling code may see (qore#6750)
DLLLOCAL int qore_cancel_visible_thread(int tid, const char* reason, const QoreThreadVisibility& vis);
#endif

//! checkpoints stack usage for debugging purposes
DLLLOCAL void checkpoint_stack_pos(const char*);

//! an object of class T of each thread that uses it, that is not destroyed by a thread-local destructor
/** A thread_local object with a destructor (a std::vector, a std::unordered_map, a pool) is destroyed by the thread's
    thread-local destructors, which the main thread runs when exit() starts, before the destructors of static objects
    and before any exit handler runs.  Qore code that a static object runs then (a Program that a module keeps at
    static scope deletes its global objects, and their Qore destructors run) used the destroyed object: a heap
    use-after-free and a crash (qore#5778).

    The object here is behind a thread_local pointer, which has no destructor and is valid for the life of the thread,
    created when the thread first uses it and released when the Qore thread ends (or, for the main thread, when
    qore_cleanup() deletes the thread's data; see qore_thread_add_exit_cleanup()).  A thread without thread data (a
    thread that runs no Qore code, or one that runs after qore_cleanup()) gets an object from get() that is never
    released; getNoThrow() gives it an object of its own instead, which the caller deletes.

    @tparam T the class of the object, default constructible
    @tparam Tag a type that identifies the use (an empty struct): each use has its own pointer
*/
template <typename T, typename Tag>
class QoreThreadLocalObject {
public:
    //! returns the calling thread's object, creating it if the thread has none
    /** @throw std::bad_alloc if the object or the registration of its release cannot be allocated; the thread then
        keeps no object, and a later call tries again
    */
    DLLLOCAL static T& get() {
        T* p = ptr;
        if (__builtin_expect(!p, 0)) {
            p = create();
        }
        return *p;
    }

    //! returns the calling thread's object, creating it if the thread has none, or nullptr if it cannot be allocated
    /** No exception is thrown for an allocation failure (but the constructor of T can throw).

        A thread without thread data does not keep the object, as nothing would release it, nor does a thread whose
        registration of the object's release cannot be allocated: \a owned is then set, and the caller deletes the
        object when it is done with it.

        @param owned set to true if the caller owns the object returned and must delete it, false otherwise
    */
    DLLLOCAL static T* getNoThrow(bool& owned) {
        owned = false;
        T* p = ptr;
        if (__builtin_expect(p != nullptr, 1)) {
            return p;
        }
#ifdef DEBUG
        if (qore_thread_test_alloc_fails()) {
            return nullptr;
        }
#endif
        p = new (std::nothrow) T;
        if (!p) {
            return nullptr;
        }
        // registered before the object is kept: an object that the thread keeps is always released
        if (qore_thread_add_exit_cleanup(release, nullptr)) {
            // no thread data, or the registration could not be allocated: the thread cannot keep the object
            owned = true;
            return p;
        }
        ptr = p;
        return p;
    }

private:
    //! creates and keeps the calling thread's object
    /** @throw std::bad_alloc if the object or its exit cleanup cannot be allocated; the thread then keeps nothing
    */
    DLLLOCAL static T* create() {
        std::unique_ptr<T> p(new T);
        // registered before the object is kept, so that the thread never keeps an object that is not released; the
        // cleanup runs only when the thread's data is deleted, on this thread, so not before the object is kept below
        // (and it would find no object then, and release nothing)
        int rc = qore_thread_add_exit_cleanup(release, nullptr);
        if (rc < 0) {
            throw std::bad_alloc();
        }
        // a thread without thread data (rc == 1) keeps the object, which is never released (see the class doc)
        ptr = p.release();
        return ptr;
    }

    //! releases the calling thread's object
    DLLLOCAL static void release(void*) {
        T* p = ptr;
        // cleared first: the destructor of T must not find the object it is destroying
        ptr = nullptr;
        delete p;
    }

    static thread_local T* ptr;
};

template <typename T, typename Tag>
thread_local T* QoreThreadLocalObject<T, Tag>::ptr = nullptr;

//! tells the async I/O controllers that a thread may be started again (a thread has ended and been joined, or the default
//! thread stack size has changed): a controller whose callback worker could not be started, with work queued for it,
//! starts one (qore#7834)
/** Takes no lock unless such a controller is registered, and then only the leaf lock of the registry; needs no Qore
    thread data (the reaper calls it) and never raises an exception
*/
DLLLOCAL void qore_async_io_worker_start_possible() noexcept;

#endif
